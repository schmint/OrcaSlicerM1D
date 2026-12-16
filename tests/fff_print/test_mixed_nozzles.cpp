#include <algorithm>
#include <catch2/catch_all.hpp>
#include <regex>
#include <sstream>
#include <string>

#include "libslic3r/ExtrusionEntityCollection.hpp"
#include "libslic3r/Layer.hpp"
#include "libslic3r/Model.hpp"
#include "libslic3r/Print.hpp"
#include "libslic3r/PrintConfig.hpp"

#include "test_helpers.hpp"

using namespace Slic3r;
using namespace Slic3r::Test;

// Two tools with nozzles of their own: 0.4 mm for everything visible, 0.8 mm for the sparse infill.
static DynamicPrintConfig mixed_nozzle_config()
{
    DynamicPrintConfig config = multifilament_config(2, {
        { "single_extruder_multi_material",     "0" },
        { "nozzle_diameter",                    "0.4,0.8" },
        { "printer_extruder_id",                "1,2" },
        { "printer_extruder_variant",           "Direct Drive Standard,Direct Drive Standard" },
        { "extruder_printable_height",          "0,0" },
        { "filament_map_mode",                  "Manual" },
        { "filament_map",                       "1,2" },
        { "min_layer_height",                   "0.08,0.16" },
        { "max_layer_height",                   "0.32,0.56" },
        { "layer_height",                       "0.2" },
        { "initial_layer_print_height",         "0.2" },
        { "line_width",                         "100%" },
        { "outer_wall_line_width",              "100%" },
        { "inner_wall_line_width",              "100%" },
        { "sparse_infill_line_width",           "100%" },
        { "internal_solid_infill_line_width",   "100%" },
        { "top_surface_line_width",             "100%" },
        { "initial_layer_line_width",           "125%" },
        { "outer_wall_filament_id",             "1" },
        { "inner_wall_filament_id",             "1" },
        { "internal_solid_filament_id",         "1" },
        { "top_surface_filament_id",            "1" },
        { "bottom_surface_filament_id",         "1" },
        { "sparse_infill_filament_id",          "2" },
        { "sparse_infill_density",              "20%" },
        { "enable_prime_tower",                 "0" },
    });
    size_flush_to_nozzles(config);
    return config;
}

// Calls fn(path) for every fill extrusion path of the first object.
template<typename Fn> static void for_each_fill_path(const Print &print, Fn fn)
{
    for (const Layer *layer : print.objects().front()->layers())
        for (const LayerRegion *region : layer->regions())
            for (const ExtrusionEntity *entity : region->fills.flatten().entities)
                if (const auto *path = dynamic_cast<const ExtrusionPath *>(entity))
                    fn(*path);
                else if (const auto *multi = dynamic_cast<const ExtrusionMultiPath *>(entity))
                    for (const ExtrusionPath &part : multi->paths)
                        fn(part);
}

TEST_CASE("A bridge width in percent is valid for nozzles of different diameters", "[MixedNozzles][Config]")
{
    DynamicPrintConfig config = mixed_nozzle_config();
    config.set_deserialize_strict("bridge_line_width", "100%");
    CHECK(config.validate().count("bridge_line_width") == 0);
    // An absolute width still has to fit the smallest nozzle.
    config.set_deserialize_strict("bridge_line_width", "0.6");
    CHECK(config.validate().count("bridge_line_width") == 1);
}

TEST_CASE("Bottom surfaces are as wide as the nozzle printing them", "[MixedNozzles][Flow]")
{
    // The internal solid infill, whose flow role the bottom surfaces share, uses the coarse nozzle.
    DynamicPrintConfig config = mixed_nozzle_config();
    config.set_deserialize_strict("internal_solid_filament_id", "2");
    Print print;
    init_and_process_print({ cube(20) }, print, config);

    // Lines get a few percent wider to fill the area evenly and narrower to close a gap, so look at the widest one.
    float bottom_width = 0.f, solid_width = 0.f;
    for_each_fill_path(print, [&](const ExtrusionPath &path) {
        if (path.role() == erBottomSurface)
            bottom_width = std::max(bottom_width, path.width);
        else if (path.role() == erSolidInfill)
            solid_width = std::max(solid_width, path.width);
    });
    // 125% of the fine nozzle on the first layer, 100% of the coarse one above.
    CHECK(bottom_width == Catch::Approx(0.5).margin(0.03));
    CHECK(solid_width == Catch::Approx(0.8).margin(0.08));
}

TEST_CASE("Combined infill is limited by the nozzle printing it", "[MixedNozzles][Infill]")
{
    const std::string solid_infill_filament = GENERATE("1", "2");
    CAPTURE(solid_infill_filament);
    DynamicPrintConfig config = mixed_nozzle_config();
    config.set_deserialize_strict({ { "infill_combination", "1" },
                                    { "infill_combination_max_layer_height", "100%" },
                                    { "internal_solid_filament_id", solid_infill_filament } });
    Print print;
    init_and_process_print({ cube(20) }, print, config);

    // Two layers of 0.2 mm fit the coarse nozzle's limit of 0.56 mm, three do not. The fine nozzle's limit of
    // 0.32 mm would allow only one, the coarse nozzle's diameter four.
    float max_height = 0.f;
    for_each_fill_path(print, [&](const ExtrusionPath &path) {
        if (path.role() == erInternalInfill)
            max_height = std::max(max_height, path.height);
    });
    CHECK(max_height == Catch::Approx(0.4).margin(1e-4));
}

TEST_CASE("A tool coming from standby is heated up before it extrudes", "[MixedNozzles][WipeTower]")
{
    const std::string interface_features = GENERATE("0", "1");
    CAPTURE(interface_features);
    DynamicPrintConfig config = mixed_nozzle_config();
    config.set_deserialize_strict({ { "enable_prime_tower", "1" },
                                    { "wipe_tower_x", "50" },
                                    { "wipe_tower_y", "50" },
                                    { "wipe_tower_type", "type2" },
                                    { "gcode_flavor", "klipper" },
                                    { "ooze_prevention", "1" },
                                    { "standby_temperature_delta", "-90" },
                                    { "nozzle_temperature", "215,215" },
                                    { "nozzle_temperature_initial_layer", "215,215" },
                                    { "nozzle_temperature_range_high", "250,250" },
                                    { "enable_tower_interface_features", interface_features } });
    // The first apply() of a new Print counts a single filament and drops the prime tower, the second keeps it.
    Print print;
    Model model;
    init_print({ cube(20) }, print, model, config);
    print.apply(model, config);
    const std::string gcode = Slic3r::Test::gcode(print);

    static const std::regex tool_change("^T\\d+"), extrusion("^G1 .*E(\\d*\\.?\\d+).*");
    int  tool_changes = 0, cold_starts = 0;
    bool waiting = false;
    std::istringstream lines(gcode);
    for (std::string line; std::getline(lines, line);) {
        if (std::regex_search(line, tool_change)) {
            // The first one selects the tool the start G-code has heated up.
            waiting = ++tool_changes > 1;
        } else if (line.rfind("M109", 0) == 0)
            waiting = false;
        else if (waiting && std::regex_match(line, extrusion)) {
            ++cold_starts;
            waiting = false;
        }
    }
    CHECK(tool_changes > 2);
    CHECK(cold_starts == 0);
}
