#include "NozzleAdvisor.hpp"

#include <algorithm>
#include <cmath>
#include <iterator>
#include <utility>

#include <tbb/blocked_range.h>
#include <tbb/parallel_for.h>

#include "ClipperUtils.hpp"
#include "Layer.hpp"
#include "MinAreaBoundingBox.hpp"
#include "Model.hpp"
#include "Print.hpp"
#include "PrintConfig.hpp"
#include "libslic3r.h"

namespace Slic3r {

// Everything below is relative to the nozzle diameter, the lines are about 5% wider.
// Below this width there is no room for two lines next to each other.
static constexpr double NARROW_WIDTH       = 1.6;
// Holes up to this size are visibly affected by the width of the line around them.
static constexpr double SMALL_HOLE         = 2.5;
// Height of a hole through the side with about ten layers of half the nozzle diameter.
static constexpr double LOW_HOLE           = 5.;
// Narrow shapes larger than this are walls, not details.
static constexpr double MAX_DETAIL_SIZE_MM = 15.;

double FineDetails::height() const
{
    double height = 0.;
    for (const t_layer_height_range &range : ranges)
        height += range.second - range.first;
    return height;
}

ObjectCrossSections object_cross_sections(const PrintObject &object)
{
    ObjectCrossSections out;
    out.object_id = object.model_object()->id();
    if (object.layers().empty())
        return out;
    const double bottom = object.layers().front()->bottom_z();
    out.sections.reserve(object.layers().size());
    for (const Layer *layer : object.layers())
        out.sections.push_back({ layer->bottom_z() - bottom, layer->print_z - bottom, layer->lslices });
    return out;
}

// 0 stands for no detail.
static double min_detail(double a, double b) { return a == 0. ? b : b == 0. ? a : std::min(a, b); }

// Width of the narrowest detail among the narrow shapes cut from a cross section.
static double narrowest_detail(const ExPolygons &shapes, double limit)
{
    double narrowest = 0.;
    // The tips of acute corners are narrow too, but smaller than this.
    const double min_area = 2. * limit * limit;
    size_t       num_strokes = 0;
    double       narrowest_stroke = 0.;
    for (const ExPolygon &shape : shapes) {
        const double area = shape.area() * SCALING_FACTOR * SCALING_FACTOR;
        if (area < 0.2 * limit * limit)
            continue;
        const MinAreaBoundigBox box(shape);
        const double side_a = double(box.width()) * SCALING_FACTOR;
        const double side_b = double(box.height()) * SCALING_FACTOR;
        const double size   = std::min(side_a, side_b);
        // The lines of lettering on the side of an object are cut across. Unlike the tips of corners they are rectangles.
        if (std::max(side_a, side_b) <= 4. * limit && area >= 0.75 * side_a * side_b) {
            ++num_strokes;
            narrowest_stroke = num_strokes == 1 ? size : std::min(narrowest_stroke, size);
            continue;
        }
        if (area < min_area)
            continue;
        // A straight line is not higher than it is wide.
        if (size < 2. * limit || size > MAX_DETAIL_SIZE_MM)
            continue;
        double perimeter = shape.contour.length();
        for (const Polygon &hole : shape.holes)
            perimeter += hole.length();
        // Exact for a long line.
        const double width = 2. * area / (perimeter * SCALING_FACTOR);
        narrowest = min_detail(narrowest, width);
    }
    // A single one is a rib or a groove.
    return num_strokes < 3 ? narrowest : min_detail(narrowest, narrowest_stroke);
}

static double fine_details_in_plane(const ExPolygons &islands, double nozzle_diameter)
{
    const double limit  = NARROW_WIDTH * nozzle_diameter;
    const float  radius = float(scale_(0.5 * limit));
    const float  sliver = float(scale_(0.04));

    double narrowest = narrowest_detail(opening_ex(diff_ex(islands, opening_ex(islands, radius)), sliver), limit);
    narrowest        = min_detail(narrowest, narrowest_detail(opening_ex(diff_ex(closing_ex(islands, radius), islands), sliver), limit));

    const double hole_limit = SMALL_HOLE * nozzle_diameter;
    for (const ExPolygon &island : islands)
        for (const Polygon &hole : island.holes) {
            const double area = std::abs(hole.area()) * SCALING_FACTOR * SCALING_FACTOR;
            if (area < 0.1 || area > hole_limit * hole_limit)
                continue;
            const MinAreaBoundigBox box(hole);
            if (double(std::max(box.width(), box.height())) * SCALING_FACTOR <= hole_limit)
                narrowest = min_detail(narrowest, double(std::min(box.width(), box.height())) * SCALING_FACTOR);
        }
    return narrowest;
}

namespace {
// A section of the search for low holes, which needs a bounded number of layers instead of every one.
struct CoarseSection
{
    size_t     first, last; // sections of the object
    double     bottom, top;
    ExPolygons islands;
    double     hole_area { 0. }; // empty here, but with material not far below and above
};
} // namespace

// Marks the sections crossed by a low round hole through the side of the object.
static void find_low_holes(const ObjectCrossSections &object, double nozzle_diameter, std::vector<double> &narrowest, const std::function<void()> &throw_if_canceled)
{
    const double limit    = LOW_HOLE * nozzle_diameter;
    const double min_step = limit / 12.;

    std::vector<CoarseSection> coarse;
    for (size_t i = 0; i < object.sections.size();) {
        size_t last = i;
        while (last + 1 < object.sections.size() && object.sections[last].top - object.sections[i].bottom < min_step - EPSILON)
            ++last;
        coarse.push_back({ i, last, object.sections[i].bottom, object.sections[last].top, object.sections[(i + last) / 2].islands, 0. });
        i = last + 1;
    }

    tbb::parallel_for(tbb::blocked_range<size_t>(0, coarse.size()), [&](const tbb::blocked_range<size_t> &range) {
        for (size_t i = range.begin(); i < range.end(); ++i) {
            throw_if_canceled();
            CoarseSection &here = coarse[i];
            // The sections a hole of up to twice the allowed height can end at.
            size_t lowest = i, highest = i;
            while (lowest > 0 && here.top - coarse[lowest - 1].top <= 2. * limit + EPSILON)
                --lowest;
            while (highest + 1 < coarse.size() && coarse[highest + 1].bottom - here.bottom <= 2. * limit + EPSILON)
                ++highest;
            if (lowest == i || highest == i)
                continue;
            auto merge = [&coarse](size_t from, size_t to) {
                ExPolygons all;
                for (size_t j = from; j <= to; ++j)
                    append(all, coarse[j].islands);
                return union_ex(all);
            };
            const float      sliver     = float(scale_(0.1));
            const ExPolygons candidates = opening_ex(diff_ex(intersection_ex(merge(lowest, i - 1), merge(i + 1, highest)), here.islands), sliver);
            if (area(candidates) * SCALING_FACTOR * SCALING_FACTOR < 1.)
                continue;
            // Starting with the farthest section below, more and more of the sections above are close enough to it.
            auto holes_up_to = [&](double height) {
                ExPolygons holes, above;
                size_t     next = i + 1;
                for (size_t j = lowest; j < i; ++j) {
                    for (; next <= highest && coarse[next].bottom - coarse[j].top <= height + EPSILON; ++next)
                        above = union_ex(above, intersection_ex(coarse[next].islands, candidates));
                    if (!above.empty())
                        holes = union_ex(holes, intersection_ex(above, coarse[j].islands));
                }
                return opening_ex(holes, sliver);
            };
            const ExPolygons low_holes = holes_up_to(limit);
            if (area(low_holes) * SCALING_FACTOR * SCALING_FACTOR < 1.)
                continue;
            // A higher round hole is low at its sides. Keep the holes that do not go on where they are higher.
            const ExPolygons higher = holes_up_to(2. * limit);
            for (const ExPolygon &hole : higher) {
                const ExPolygons low = intersection_ex(low_holes, hole);
                if (area(low) >= 0.9 * hole.area())
                    here.hole_area += area(low) * SCALING_FACTOR * SCALING_FACTOR;
            }
            if (here.hole_area < 1.)
                here.hole_area = 0.;
        }
    });

    for (size_t i = 0; i < coarse.size();) {
        if (coarse[i].hole_area == 0.) {
            ++i;
            continue;
        }
        size_t end = i;
        double smallest = coarse[i].hole_area, largest = smallest;
        for (; end < coarse.size() && coarse[end].hole_area > 0.; ++end) {
            smallest = std::min(smallest, coarse[end].hole_area);
            largest  = std::max(largest, coarse[end].hole_area);
        }
        // A slot with a flat top and bottom does not depend on the layer height.
        if (smallest < 0.85 * largest)
            for (size_t j = i; j < end; ++j)
                for (size_t k = coarse[j].first; k <= coarse[j].last; ++k)
                    narrowest[k] = min_detail(narrowest[k], std::min(limit, coarse[end - 1].top - coarse[i].bottom));
        i = end;
    }
}

FineDetails find_fine_details(const ObjectCrossSections &object, double nozzle_diameter, const std::function<void()> &throw_if_canceled)
{
    FineDetails out;
    if (object.sections.empty() || nozzle_diameter < EPSILON)
        return out;

    std::vector<double> narrowest(object.sections.size(), 0.);
    tbb::parallel_for(tbb::blocked_range<size_t>(0, object.sections.size()), [&](const tbb::blocked_range<size_t> &range) {
        for (size_t i = range.begin(); i < range.end(); ++i) {
            throw_if_canceled();
            narrowest[i] = fine_details_in_plane(object.sections[i].islands, nozzle_diameter);
        }
    });
    find_low_holes(object, nozzle_diameter, narrowest, throw_if_canceled);

    // Printing a little more around the details with the fine nozzle costs less than switching back and forth.
    const double merge_distance = 2.5 * nozzle_diameter;
    for (size_t i = 0; i < narrowest.size(); ++i) {
        if (narrowest[i] == 0.)
            continue;
        out.narrowest       = min_detail(out.narrowest, narrowest[i]);
        const double bottom = i == 0 ? 0. : object.sections[i - 1].bottom;
        const double top    = object.sections[std::min(i + 1, narrowest.size() - 1)].top;
        if (!out.ranges.empty() && bottom - out.ranges.back().second < merge_distance)
            out.ranges.back().second = top;
        else
            out.ranges.emplace_back(bottom, top);
    }
    return out;
}

bool nozzle_advice_possible(const ModelObject &object)
{
    if (!object.layer_config_ranges.empty() || !object.layer_height_profile.empty() || object.is_mm_painted() || object.config.has("layer_height"))
        return false;
    for (const char *key : { "outer_wall_filament_id", "inner_wall_filament_id", "sparse_infill_filament_id", "internal_solid_filament_id",
                             "top_surface_filament_id", "bottom_surface_filament_id" })
        if (const ConfigOption *filament = object.config.option(key); filament != nullptr && filament->getInt() > 0)
            return false;
    const int filament = object.config.has("extruder") ? object.config.extruder() : 1;
    return std::all_of(object.volumes.begin(), object.volumes.end(), [filament](const ModelVolume *volume) {
        return volume->is_model_part() && (!volume->config.has("extruder") || volume->config.extruder() == 0 || volume->config.extruder() == filament);
    });
}

void NozzleProposal::apply_to(Model &model) const
{
    for (const ObjectChange &change : objects) {
        const auto it = std::find_if(model.objects.begin(), model.objects.end(), [&change](const ModelObject *object) { return object->id() == change.object_id; });
        if (it == model.objects.end())
            continue;
        ModelObject &object = **it;
        switch (kind) {
        case Kind::CoarseInfill:
            object.config.set("sparse_infill_filament_id", filament);
            break;
        case Kind::CoarseObjects:
            object.config.set("extruder", filament);
            for (ModelVolume *volume : object.volumes)
                volume->config.erase("extruder");
            break;
        case Kind::FineDetails:
            break;
        }
        // Lets the larger nozzle print thicker layers, and different layer heights share a prime tower.
        object.config.set("layer_height_by_nozzle", true);
        for (const t_layer_height_range &range : change.detail_ranges) {
            ModelConfig config;
            config.set("extruder", detail_filament);
            config.set("layer_height", detail_layer_height);
            object.layer_config_ranges[range] = std::move(config);
        }
    }
}

double detail_layer_height(double layer_height, double nozzle_diameter, double min_layer_height, double max_layer_height)
{
    if (max_layer_height <= 0.)
        max_layer_height = 0.75 * nozzle_diameter;
    const double preferred = 0.5 * nozzle_diameter;
    double       best      = 0.;
    for (int divisor = 1; layer_height / divisor >= std::max(min_layer_height, 0.01) - EPSILON; ++divisor) {
        const double height = layer_height / divisor;
        if (height <= max_layer_height + EPSILON && (best == 0. || std::abs(height - preferred) < std::abs(best - preferred) - EPSILON))
            best = height;
    }
    return best;
}

std::vector<t_layer_height_range> align_detail_ranges(const std::vector<t_layer_height_range> &ranges, double object_height, double first_layer_height,
                                                      double layer_height, bool first_layer_allowed)
{
    std::vector<t_layer_height_range> out;
    for (const t_layer_height_range &range : ranges) {
        double bottom = first_layer_height + std::floor((range.first - first_layer_height) / layer_height + 0.01) * layer_height;
        double top    = first_layer_height + std::ceil((range.second - first_layer_height) / layer_height - 0.01) * layer_height;
        if (bottom < first_layer_height - EPSILON)
            bottom = first_layer_allowed ? 0. : first_layer_height;
        // Do not leave less than a layer above the range.
        if (top > object_height - layer_height)
            top = object_height;
        if (top <= bottom + EPSILON)
            continue;
        if (!out.empty() && bottom < out.back().second + EPSILON)
            out.back().second = std::max(out.back().second, top);
        else
            out.emplace_back(bottom, top);
    }
    return out;
}

} // namespace Slic3r
