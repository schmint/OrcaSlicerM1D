#include <cmath>
#include <string>
#include <utility>
#include <vector>

#include <catch2/catch_all.hpp>

#include "libslic3r/ClipperUtils.hpp"
#include "libslic3r/ExPolygon.hpp"
#include "libslic3r/Layer.hpp"
#include "libslic3r/Model.hpp"
#include "libslic3r/NozzleAdvisor.hpp"
#include "libslic3r/Point.hpp"
#include "libslic3r/Polygon.hpp"
#include "libslic3r/Print.hpp"
#include "libslic3r/PrintConfig.hpp"
#include "libslic3r/Slicing.hpp"
#include "libslic3r/TriangleMesh.hpp"
#include "libslic3r/libslic3r.h"

#include "test_helpers.hpp"

using namespace Slic3r;
using namespace Slic3r::Test;
using Catch::Matchers::WithinAbs;

namespace {

constexpr double LAYER_HEIGHT = 0.2;

Polygon rectangle(double x, double y, double width, double depth)
{
    return Polygon({ Point::new_scale(x, y), Point::new_scale(x + width, y), Point::new_scale(x + width, y + depth), Point::new_scale(x, y + depth) });
}

Polygon circle(double x, double y, double diameter)
{
    Polygon out;
    for (int i = 0; i < 48; ++i)
        out.points.push_back(Point::new_scale(x + 0.5 * diameter * std::cos(2. * PI * i / 48.), y + 0.5 * diameter * std::sin(2. * PI * i / 48.)));
    return out;
}

// The letter L, 6 mm high, with lines of the given width.
Polygon letter(double x, double y, double line)
{
    return Polygon({ Point::new_scale(x, y), Point::new_scale(x + 4., y), Point::new_scale(x + 4., y + line), Point::new_scale(x + line, y + line),
                     Point::new_scale(x + line, y + 6.), Point::new_scale(x, y + 6.) });
}

// An object `height` high whose cross section at a height is given by `islands`.
template<typename Fn> ObjectCrossSections object_of(double height, Fn islands)
{
    ObjectCrossSections out;
    const int           layers = int(std::round(height / LAYER_HEIGHT));
    for (int i = 0; i < layers; ++i)
        out.sections.push_back({ i * LAYER_HEIGHT, (i + 1) * LAYER_HEIGHT, islands((i + 0.5) * LAYER_HEIGHT) });
    return out;
}

// Two tools with nozzles of 0.4 mm and `other` mm.
DynamicPrintConfig two_nozzles(double other, const char *min_layer_height, const char *max_layer_height)
{
    DynamicPrintConfig config = multifilament_config(2, {
        { "single_extruder_multi_material", "0" },
        { "nozzle_diameter",                "0.4," + std::to_string(other) },
        { "printer_extruder_id",            "1,2" },
        { "printer_extruder_variant",       "Direct Drive Standard,Direct Drive Standard" },
        { "extruder_printable_height",      "0,0" },
        { "filament_map_mode",              "Manual" },
        { "filament_map",                   "1,2" },
        { "min_layer_height",               min_layer_height },
        { "max_layer_height",               max_layer_height },
        { "layer_height",                   "0.2" },
        { "initial_layer_print_height",     "0.24" },
        { "printer_variant",                "0.4" },
        { "layer_height_by_nozzle",         "1" },
        { "sparse_infill_density",          "20%" },
        { "enable_prime_tower",             "1" },
        { "wipe_tower_x",                   "50" },
        { "wipe_tower_y",                   "50" },
        { "wipe_tower_type",                "type2" },
        { "layer_change_gcode",             "G92 E0" },
    });
    // Every object prints with its own filament.
    for (const char *key : { "outer_wall_filament_id", "inner_wall_filament_id", "sparse_infill_filament_id", "internal_solid_filament_id",
                             "top_surface_filament_id", "bottom_surface_filament_id" })
        config.set_deserialize_strict(key, "0");
    config.set_deserialize_strict({ { "line_width", "100%" }, { "outer_wall_line_width", "100%" }, { "inner_wall_line_width", "100%" },
                                    { "sparse_infill_line_width", "100%" }, { "internal_solid_infill_line_width", "100%" },
                                    { "top_surface_line_width", "100%" }, { "initial_layer_line_width", "125%" } });
    size_flush_to_nozzles(config);
    return config;
}

} // namespace

TEST_CASE("Lettering is a fine detail for a nozzle too wide for its lines", "[NozzleAdvisor]")
{
    // Raised on the upper millimeter, or engraved into it.
    const bool       engraved = GENERATE(false, true);
    const double     line     = GENERATE(0.5, 1.2);
    const ExPolygons base     = { ExPolygon(rectangle(0, 0, 40, 20)) };
    const Polygons   letters  = { letter(5, 5, line), letter(15, 5, line), letter(25, 5, line) };
    const ObjectCrossSections object = object_of(4., [&](double z) {
        return z < 3. ? base : engraved ? diff_ex(base, letters) : union_ex(letters);
    });
    CAPTURE(engraved, line);

    const FineDetails details = find_fine_details(object, 0.4);
    if (line < 2. * 0.4) {
        REQUIRE(details.ranges.size() == 1);
        // With a margin of a layer.
        CHECK_THAT(details.ranges.front().first, WithinAbs(3. - LAYER_HEIGHT, EPSILON));
        CHECK_THAT(details.ranges.front().second, WithinAbs(4., EPSILON));
        CHECK_THAT(details.narrowest, WithinAbs(line, 0.1));
    } else
        CHECK(details.empty());
    CHECK(find_fine_details(object, 0.2).empty());
}

TEST_CASE("Small holes are fine details and large ones are not", "[NozzleAdvisor]")
{
    const double diameter = GENERATE(1.5, 3., 8.);
    const ObjectCrossSections object = object_of(10., [&](double z) {
        const ExPolygons base = { ExPolygon(rectangle(0, 0, 40, 20)) };
        return z < 5. ? base : diff_ex(base, Polygons{ circle(20, 10, diameter) });
    });
    CAPTURE(diameter);
    for (double nozzle : { 0.2, 0.4, 0.8 }) {
        CAPTURE(nozzle);
        const bool expected = diameter < 2.5 * nozzle || (diameter > 1. && diameter < 2. && nozzle == 0.8);
        const FineDetails details = find_fine_details(object, nozzle);
        CHECK(details.empty() != expected);
        if (expected)
            CHECK(details.ranges.front().first > 4.);
    }
}

TEST_CASE("A round screw hole through the side needs the finer nozzle only where it is", "[NozzleAdvisor]")
{
    // A hole of 3 mm around the height of 15 mm.
    const ObjectCrossSections object = object_of(30., [](double z) {
        const ExPolygons base   = { ExPolygon(rectangle(0, 0, 20, 20)) };
        const double     offset = z - 15.;
        if (std::abs(offset) >= 1.5)
            return base;
        const double width = 2. * std::sqrt(1.5 * 1.5 - offset * offset);
        return diff_ex(base, Polygons{ rectangle(10. - 0.5 * width, -1., width, 22.) });
    });
    const FineDetails details = find_fine_details(object, 0.8);
    REQUIRE(details.ranges.size() == 1);
    CHECK_THAT(details.ranges.front().first, WithinAbs(13.5, 0.6));
    CHECK_THAT(details.ranges.front().second, WithinAbs(16.5, 0.6));
    CHECK(find_fine_details(object, 0.4).empty());
}

TEST_CASE("Plain walls, ribs and corners are no fine details", "[NozzleAdvisor]")
{
    const ObjectCrossSections tube = object_of(20., [](double) {
        return diff_ex(Polygons{ rectangle(0, 0, 60, 60) }, Polygons{ rectangle(0.5, 0.5, 59, 59) });
    });
    const ObjectCrossSections rib = object_of(20., [](double) { return ExPolygons{ ExPolygon(rectangle(0, 0, 12, 0.5)) }; });
    const ObjectCrossSections wedge = object_of(20., [](double) {
        return ExPolygons{ ExPolygon(Polygon({ Point::new_scale(0., 0.), Point::new_scale(40., 0.), Point::new_scale(0., 8.) })) };
    });
    for (const ObjectCrossSections &object : { tube, rib, wedge })
        CHECK(find_fine_details(object, 0.4).empty());
}

TEST_CASE("The layer height of details divides the layer height of the print", "[NozzleAdvisor]")
{
    CHECK_THAT(detail_layer_height(0.2, 0.2, 0.04, 0.16), WithinAbs(0.1, EPSILON));
    CHECK_THAT(detail_layer_height(0.2, 0.4, 0.08, 0.32), WithinAbs(0.2, EPSILON));
    CHECK_THAT(detail_layer_height(0.28, 0.2, 0.04, 0.16), WithinAbs(0.28 / 3., EPSILON));
    // Too thin for the nozzle.
    CHECK(detail_layer_height(0.1, 0.8, 0.16, 0.56) == 0.);
}

TEST_CASE("Ranges of details end on the layers of the rest of the object", "[NozzleAdvisor]")
{
    const double first = 0.24, layer = 0.4, height = 30.24;
    const std::vector<t_layer_height_range> aligned = align_detail_ranges({ { 0.1, 1.1 }, { 10., 11. }, { 29.5, 30.1 } }, height, first, layer, false);
    REQUIRE(aligned.size() == 3);
    // The nozzle for the details cannot print the first layer.
    CHECK_THAT(aligned[0].first, WithinAbs(first, EPSILON));
    for (size_t i = 0; i < 2; ++i)
        for (double z : { aligned[i].first, aligned[i].second }) {
            const double layers = (z - first) / layer;
            CHECK_THAT(layers, WithinAbs(std::round(layers), 1e-6));
        }
    CHECK(aligned[1].first <= 10.);
    CHECK(aligned[1].second >= 11.);
    // No sliver above the last range.
    CHECK_THAT(aligned[2].second, WithinAbs(height, EPSILON));
    CHECK(align_detail_ranges({ { 0.1, 1.1 } }, height, first, layer, true).front().first == 0.);
}

TEST_CASE("A proposal changes only the objects it names", "[NozzleAdvisor]")
{
    const DynamicPrintConfig config = two_nozzles(0.8, "0.08,0.16", "0.32,0.56");
    Print print;
    Model model;
    init_print({ cube(20), cube(20) }, print, model, config);
    ModelObject &changed = *model.objects.front(), &other = *model.objects.back();
    REQUIRE(nozzle_advice_possible(changed));

    NozzleProposal proposal;
    proposal.nozzle_diameter = 0.8;
    proposal.filament        = 2;
    proposal.objects         = { { changed.id(), {} } };
    SECTION("infill")
    {
        proposal.kind = NozzleProposal::Kind::CoarseInfill;
        proposal.apply_to(model);
        print.apply(model, config);
        CHECK(print.objects().front()->all_regions().front().get().config().sparse_infill_filament_id.value == 2);
        CHECK(print.objects().front()->all_regions().front().get().config().outer_wall_filament_id.value == 1);
        CHECK_THAT(print.objects().front()->config().layer_height.value, WithinAbs(0.2, EPSILON));
    }
    SECTION("the whole object except its details")
    {
        proposal.kind                = NozzleProposal::Kind::CoarseObjects;
        proposal.detail_filament     = 1;
        proposal.detail_layer_height = 0.2;
        proposal.objects.front().detail_ranges = { { 8.24, 12.24 } };
        proposal.apply_to(model);
        print.apply(model, config);
        CHECK(print.validate().string == "");
        print.process();
        for (const Layer *layer : print.objects().front()->layers()) {
            if (layer->id() == 0)
                continue;
            CAPTURE(layer->print_z);
            const bool detail = layer->slice_z > 8.24 && layer->slice_z < 12.24;
            CHECK_THAT(layer->height, WithinAbs(detail ? 0.2 : 0.4, 0.01));
        }
    }
    // The user's choice from now on.
    CHECK_FALSE(nozzle_advice_possible(changed));
    CHECK(nozzle_advice_possible(other));
    CHECK(other.config.empty());
}

TEST_CASE("A fine nozzle for details does not have to print the first layer", "[NozzleAdvisor][LayerHeight]")
{
    // The first layer is thicker than the fine nozzle is wide.
    const DynamicPrintConfig config = two_nozzles(0.2, "0.08,0.04", "0.32,0.16");
    Print print;
    Model model;
    init_print({ cube(20) }, print, model, config);

    NozzleProposal proposal;
    proposal.kind                = NozzleProposal::Kind::FineDetails;
    proposal.nozzle_diameter     = 0.2;
    proposal.filament            = 2;
    proposal.detail_filament     = 2;
    proposal.detail_layer_height = detail_layer_height(0.2, 0.2, 0.04, 0.16);
    const bool first_layer_too   = GENERATE(false, true);
    proposal.objects             = { { model.objects.front()->id(), { first_layer_too ? t_layer_height_range { 0., 2.24 } : t_layer_height_range { 8.24, 12.24 } } } };
    proposal.apply_to(model);
    print.apply(model, config);
    CAPTURE(first_layer_too);
    CHECK(print.validate().string.empty() != first_layer_too);
    if (!first_layer_too) {
        print.process();
        for (const Layer *layer : print.objects().front()->layers()) {
            if (layer->id() == 0)
                continue;
            CAPTURE(layer->print_z);
            const bool detail = layer->slice_z > 8.24 && layer->slice_z < 12.24;
            CHECK_THAT(layer->height, WithinAbs(detail ? 0.1 : 0.2, 0.01));
        }
    }
}
