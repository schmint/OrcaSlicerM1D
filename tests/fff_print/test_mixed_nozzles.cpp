#include <algorithm>
#include <catch2/catch_all.hpp>
#include <regex>
#include <sstream>
#include <string>

#include "libslic3r/ExtrusionEntityCollection.hpp"
#include "libslic3r/GCode/ToolOrdering.hpp"
#include "libslic3r/Layer.hpp"
#include "libslic3r/Model.hpp"
#include "libslic3r/NozzleProcessSettings.hpp"
#include "libslic3r/Print.hpp"
#include "libslic3r/PrintConfig.hpp"
#include "libslic3r/Slicing.hpp"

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

TEST_CASE("Infill of a coarser nozzle is combined without asking when layers follow the nozzle", "[MixedNozzles][Infill]")
{
    // Infill printed by the coarse nozzle, by the fine one, and walls printed by the coarse nozzle as well.
    const auto [wall_filament, infill_filament, by_nozzle, expected] = GENERATE(table<std::string, std::string, std::string, double>({
        { "1", "2", "1", 0.4 }, { "1", "2", "0", 0.2 }, { "1", "1", "1", 0.2 }, { "2", "2", "1", 0.2 } }));
    CAPTURE(wall_filament, infill_filament, by_nozzle);
    DynamicPrintConfig config = mixed_nozzle_config();
    config.set_deserialize_strict({ { "infill_combination", "0" },
                                    { "layer_height_by_nozzle", by_nozzle },
                                    { "outer_wall_filament_id", wall_filament },
                                    { "sparse_infill_filament_id", infill_filament } });
    Print print;
    init_and_process_print({ cube(20) }, print, config);

    float max_height = 0.f;
    for_each_fill_path(print, [&](const ExtrusionPath &path) {
        if (path.role() == erInternalInfill)
            max_height = std::max(max_height, path.height);
    });
    CHECK(max_height == Catch::Approx(expected).margin(1e-4));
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
    // The speed set on the printer survives the tool changes.
    CHECK(gcode.find("M220") == std::string::npos);
}

TEST_CASE("Objects of different nozzles share a prime tower when their layers line up", "[MixedNozzles][WipeTower]")
{
    // The first cube is printed by the 0.4 mm nozzle, the second one by the 0.8 mm nozzle.
    DynamicPrintConfig config = mixed_nozzle_config();
    config.set_deserialize_strict({ { "enable_prime_tower", "1" },
                                    { "wipe_tower_x", "50" },
                                    { "wipe_tower_y", "50" },
                                    { "wipe_tower_type", "type2" },
                                    { "outer_wall_filament_id", "0" },
                                    { "inner_wall_filament_id", "0" },
                                    { "internal_solid_filament_id", "0" },
                                    { "top_surface_filament_id", "0" },
                                    { "bottom_surface_filament_id", "0" },
                                    { "sparse_infill_filament_id", "0" },
                                    { "layer_change_gcode", "G92 E0" } });
    Print print;
    Model model;
    init_print({ cube(20), cube(20) }, print, model, config);
    model.objects.front()->config.set("extruder", 1);
    model.objects.back()->config.set("extruder", 2);

    SECTION("Every layer of the coarse nozzle ends with a layer of the fine one")
    {
        // 0.56 mm exceeds the diameter of the fine nozzle, which does not print this object.
        const double layer_height = GENERATE(0.4, 0.56);
        CAPTURE(layer_height);
        if (layer_height == 0.56)
            config.set_deserialize_strict("layer_height", "0.28");
        model.objects.back()->config.set("layer_height", layer_height);
        print.apply(model, config);
        print.apply(model, config);
        CHECK(print.validate().string == "");
        print.process();

        const PrintObject &fine = *print.objects().front(), &coarse = *print.objects().back();
        CHECK(fine.layers()[1]->height == Catch::Approx(layer_height / 2));
        CHECK(coarse.layers()[1]->height == Catch::Approx(layer_height));
        REQUIRE(print.has_wipe_tower());
        // The tower grows by the thin layers as long as both objects print.
        for (const LayerTools &layer_tools : print.wipe_tower_data().tool_ordering.layer_tools())
            if (layer_tools.has_wipe_tower && layer_tools.print_z > 0.3 && layer_tools.print_z < 19.)
                CHECK(layer_tools.wipe_tower_layer_height == Catch::Approx(layer_height / 2).margin(1e-4));
    }
    SECTION("Layers that do not line up are rejected")
    {
        model.objects.back()->config.set("layer_height", 0.3);
        print.apply(model, config);
        print.apply(model, config);
        CHECK(print.validate().string != "");
    }
    SECTION("Layers thicker than the nozzle printing them are rejected")
    {
        model.objects.front()->config.set("layer_height", 0.6);
        print.apply(model, config);
        print.apply(model, config);
        CHECK(print.validate().string != "");
    }
}

TEST_CASE("The layer height follows the nozzles printing an object", "[MixedNozzles][LayerHeight]")
{
    DynamicPrintConfig config = mixed_nozzle_config();
    config.set_deserialize_strict({ { "layer_height_by_nozzle", "1" },
                                    { "outer_wall_filament_id", "0" },
                                    { "inner_wall_filament_id", "0" },
                                    { "internal_solid_filament_id", "0" },
                                    { "top_surface_filament_id", "0" },
                                    { "bottom_surface_filament_id", "0" },
                                    { "sparse_infill_filament_id", "0" } });
    Print print;
    Model model;
    init_print({ cube(20), cube(20) }, print, model, config);
    ModelObject &fine = *model.objects.front(), &coarse = *model.objects.back();
    fine.config.set("extruder", 1);
    coarse.config.set("extruder", 2);
    const auto layer_height = [&](size_t idx_object) {
        print.apply(model, config);
        return print.objects()[idx_object]->config().layer_height.value;
    };

    SECTION("A coarse nozzle takes as many layers as it can print")
    {
        CHECK(layer_height(0) == Catch::Approx(0.2));
        CHECK(layer_height(1) == Catch::Approx(0.4));
        // Twice 0.32 mm would exceed the limit of 0.56 mm.
        config.set_deserialize_strict("layer_height", "0.32");
        CHECK(layer_height(1) == Catch::Approx(0.32));
    }
    SECTION("An object also printed by the fine nozzle keeps the thin layers")
    {
        coarse.config.set("outer_wall_filament_id", 1);
        CHECK(layer_height(1) == Catch::Approx(0.2));
    }
    SECTION("Without a finer nozzle in the print there is nothing to adapt to")
    {
        fine.config.set("extruder", 2);
        CHECK(layer_height(0) == Catch::Approx(0.2));
        CHECK(layer_height(1) == Catch::Approx(0.2));
        // A change to one object updates the other one.
        fine.config.set("extruder", 1);
        CHECK(layer_height(1) == Catch::Approx(0.4));
    }
    SECTION("A layer height of the object takes precedence")
    {
        coarse.config.set("layer_height", 0.2);
        CHECK(layer_height(1) == Catch::Approx(0.2));
    }
    SECTION("Switched off, all objects use the layer height of the process")
    {
        config.set_deserialize_strict("layer_height_by_nozzle", "0");
        CHECK(layer_height(1) == Catch::Approx(0.2));
    }
    SECTION("Applying the same model again changes nothing")
    {
        print.apply(model, config);
        CHECK(print.apply(model, config) == PrintBase::APPLY_STATUS_UNCHANGED);
    }
}

TEST_CASE("The layer height of the profile belongs to the nozzle the profile is made for", "[MixedNozzles][LayerHeight]")
{
    // Only the coarse nozzle prints.
    DynamicPrintConfig config = mixed_nozzle_config();
    config.set_deserialize_strict({ { "layer_height_by_nozzle", "1" },
                                    { "outer_wall_filament_id", "0" },
                                    { "inner_wall_filament_id", "0" },
                                    { "internal_solid_filament_id", "0" },
                                    { "top_surface_filament_id", "0" },
                                    { "bottom_surface_filament_id", "0" },
                                    { "sparse_infill_filament_id", "0" } });
    const auto [variant, expected] = GENERATE(table<std::string, double>({ { "0.4", 0.4 }, { "0.8", 0.2 }, { "", 0.2 } }));
    CAPTURE(variant);
    config.option<ConfigOptionString>("printer_variant", true)->value = variant;
    Print print;
    Model model;
    init_print({ cube(20) }, print, model, config);
    model.objects.front()->config.set("extruder", 2);
    print.apply(model, config);
    CHECK(print.objects().front()->config().layer_height.value == Catch::Approx(expected));
}

TEST_CASE("A profile made for a larger nozzle gives smaller nozzles a fraction of its layer height", "[MixedNozzles][LayerHeight]")
{
    // A profile for the 0.8 mm nozzle, on a printer variant for 0.4 mm.
    DynamicPrintConfig config = mixed_nozzle_config();
    config.set_deserialize_strict({ { "layer_height_by_nozzle", "1" },
                                    { "layer_height", "0.4" },
                                    { "initial_layer_print_height", "0.4" },
                                    { "profile_nozzle_diameter", "0.8" },
                                    { "outer_wall_filament_id", "0" },
                                    { "inner_wall_filament_id", "0" },
                                    { "internal_solid_filament_id", "0" },
                                    { "top_surface_filament_id", "0" },
                                    { "bottom_surface_filament_id", "0" },
                                    { "sparse_infill_filament_id", "0" } });
    config.option<ConfigOptionString>("printer_variant", true)->value = "0.4";
    // The tools of the first and of the second object.
    const auto [first, second, first_height, second_height] =
        GENERATE(table<int, int, double, double>({ { 2, 2, 0.4, 0.4 }, { 1, 1, 0.2, 0.2 }, { 1, 2, 0.2, 0.4 } }));
    CAPTURE(first, second);
    Print print;
    Model model;
    init_print({ cube(20), cube(20) }, print, model, config);
    model.objects[0]->config.set("extruder", first);
    model.objects[1]->config.set("extruder", second);
    print.apply(model, config);
    CHECK(print.objects()[0]->config().layer_height.value == Catch::Approx(first_height));
    CHECK(print.objects()[1]->config().layer_height.value == Catch::Approx(second_height));
}

// The values of a process preset for the 0.8 mm nozzle, as PresetBundle::full_config() hands them to the print.
static void add_coarse_nozzle_preset(DynamicPrintConfig &config, const std::string &layer_height)
{
    DynamicPrintConfig preset;
    preset.set_deserialize_strict({ { "layer_height", layer_height },
                                    { "outer_wall_speed", "120" },
                                    { "sparse_infill_speed", "100" },
                                    { "sparse_infill_line_width", "102.5%" } });
    config.set_key_value("nozzle_process_settings", new ConfigOptionStrings({ NozzleProcessSettings::serialize(0.8, preset) }));
}

TEST_CASE("Each feature takes the speeds and widths of the process preset of its nozzle", "[MixedNozzles][NozzleProcess]")
{
    // The walls with the 0.4 mm nozzle the process preset is made for, the infill with the 0.8 mm one.
    DynamicPrintConfig config = mixed_nozzle_config();
    config.set_deserialize_strict({ { "profile_nozzle_diameter", "0.4" }, { "outer_wall_speed", "200" }, { "sparse_infill_speed", "270" } });
    add_coarse_nozzle_preset(config, "0.4");
    Print print;
    Model model;
    init_print({ cube(20) }, print, model, config);
    const auto region_config = [&]() -> const PrintRegionConfig & {
        print.apply(model, config);
        return print.objects().front()->printing_region(0).config();
    };

    SECTION("Only the features of the nozzle change")
    {
        const PrintRegionConfig &region = region_config();
        CHECK(region.sparse_infill_speed.get_at(0) == Catch::Approx(100.));
        CHECK(region.sparse_infill_line_width.value == Catch::Approx(102.5));
        CHECK(region.outer_wall_speed.get_at(0) == Catch::Approx(200.));
        // Infill combined over several layers aims for the layer height of the preset.
        CHECK(region.infill_combination_max_layer_height.get_abs_value(0.8) == Catch::Approx(0.4));
    }
    SECTION("A value the user set on the object stays")
    {
        model.objects.front()->config.set_key_value("sparse_infill_speed", new ConfigOptionFloatsNullable({ 50. }));
        CHECK(region_config().sparse_infill_speed.get_at(0) == Catch::Approx(50.));
    }
    SECTION("Walls printed by the coarse nozzle take its speed as well")
    {
        model.objects.front()->config.set("outer_wall_filament_id", 2);
        CHECK(region_config().outer_wall_speed.get_at(0) == Catch::Approx(120.));
    }
    SECTION("Another preset for the nozzle changes the print")
    {
        region_config();
        DynamicPrintConfig preset;
        preset.set_deserialize_strict({ { "layer_height", "0.4" }, { "sparse_infill_speed", "80" } });
        config.set_key_value("nozzle_process_settings", new ConfigOptionStrings({ NozzleProcessSettings::serialize(0.8, preset) }));
        CHECK(region_config().sparse_infill_speed.get_at(0) == Catch::Approx(80.));
        CHECK(print.apply(model, config) == PrintBase::APPLY_STATUS_UNCHANGED);
    }
}

TEST_CASE("The layers of a nozzle aim for the layer height of its process preset", "[MixedNozzles][NozzleProcess][LayerHeight]")
{
    // A fine object and a coarse one, under a process preset for the 0.4 mm nozzle with 0.16 mm layers.
    DynamicPrintConfig config = mixed_nozzle_config();
    config.set_deserialize_strict({ { "layer_height_by_nozzle", "1" },
                                    { "layer_height", "0.16" },
                                    { "initial_layer_print_height", "0.2" },
                                    { "profile_nozzle_diameter", "0.4" },
                                    { "outer_wall_filament_id", "0" },
                                    { "inner_wall_filament_id", "0" },
                                    { "internal_solid_filament_id", "0" },
                                    { "top_surface_filament_id", "0" },
                                    { "bottom_surface_filament_id", "0" },
                                    { "sparse_infill_filament_id", "0" } });
    // Without a preset of its own the nozzle takes twice the layers of the 0.4 mm one, as twice its diameter.
    const auto [preset_height, expected] = GENERATE(table<std::string, double>({ { "", 0.32 }, { "0.48", 0.48 }, { "0.4", 0.32 }, { "0.24", 0.16 } }));
    CAPTURE(preset_height);
    if (! preset_height.empty())
        add_coarse_nozzle_preset(config, preset_height);
    Print print;
    Model model;
    init_print({ cube(20), cube(20) }, print, model, config);
    model.objects[0]->config.set("extruder", 1);
    model.objects[1]->config.set("extruder", 2);
    print.apply(model, config);
    CHECK(print.objects()[0]->config().layer_height.value == Catch::Approx(0.16));
    CHECK(print.objects()[1]->config().layer_height.value == Catch::Approx(expected));
}

TEST_CASE("The process preset picked for a nozzle is kept by diameter", "[NozzleProcess]")
{
    std::vector<std::string> entries;
    set_nozzle_process_preset(entries, 0.8, "0.40mm Standard @Printer 0.8 nozzle");
    set_nozzle_process_preset(entries, 0.6, "0.30mm Standard @Printer 0.6 nozzle");
    CHECK(nozzle_process_preset(entries, 0.8) == "0.40mm Standard @Printer 0.8 nozzle");
    // A new choice replaces the old one, and none leaves it to the automatic choice.
    set_nozzle_process_preset(entries, 0.8, "0.48mm Standard @Printer 0.8 nozzle");
    CHECK(nozzle_process_preset(entries, 0.8) == "0.48mm Standard @Printer 0.8 nozzle");
    set_nozzle_process_preset(entries, 0.8, "");
    CHECK(nozzle_process_preset(entries, 0.8).empty());
    CHECK(entries.size() == 1);
}

TEST_CASE("The layer height of a nozzle follows the profile made for another one", "[MixedNozzles][LayerHeight]")
{
    // Larger nozzles print multiples, as far as their limits allow.
    CHECK(nozzle_layer_height(0.8, 0.4, 0.2, 0.16, 0.56) == Catch::Approx(0.4));
    CHECK(nozzle_layer_height(0.8, 0.4, 0.3, 0.16, 0.56) == Catch::Approx(0.3));
    CHECK(nozzle_layer_height(0.4, 0.4, 0.2, 0.08, 0.32) == Catch::Approx(0.2));
    // Smaller ones the fraction nearest to the layer height scaled to them.
    CHECK(nozzle_layer_height(0.4, 0.8, 0.4, 0.08, 0.32) == Catch::Approx(0.2));
    CHECK(nozzle_layer_height(0.2, 0.8, 0.4, 0.04, 0.16) == Catch::Approx(0.1));
    CHECK(nozzle_layer_height(0.2, 0.4, 0.28, 0.04, 0.16) == Catch::Approx(0.14));
    // Of two that are as near, the thicker one.
    CHECK(nozzle_layer_height(0.6, 0.8, 0.4, 0.12, 0.42) == Catch::Approx(0.4));
    // Never thicker than the nozzle allows.
    CHECK(nozzle_layer_height(0.4, 0.8, 0.56, 0.3, 0.32) == Catch::Approx(0.28));
}

TEST_CASE("A fine nozzle prints a height range of an otherwise coarse object", "[MixedNozzles][LayerHeight]")
{
    DynamicPrintConfig config = mixed_nozzle_config();
    config.set_deserialize_strict({ { "layer_height_by_nozzle", "1" },
                                    { "initial_layer_print_height", "0.24" },
                                    { "enable_prime_tower", "1" },
                                    { "wipe_tower_x", "50" },
                                    { "wipe_tower_y", "50" },
                                    { "wipe_tower_type", "type2" },
                                    { "outer_wall_filament_id", "0" },
                                    { "inner_wall_filament_id", "0" },
                                    { "internal_solid_filament_id", "0" },
                                    { "top_surface_filament_id", "0" },
                                    { "bottom_surface_filament_id", "0" },
                                    { "sparse_infill_filament_id", "0" },
                                    { "layer_change_gcode", "G92 E0" } });
    const size_t num_objects = GENERATE(1, 2);
    CAPTURE(num_objects);
    Print print;
    Model model;
    init_print(std::vector<TriangleMesh>(num_objects, cube(20)), print, model, config);
    ModelObject &object = *model.objects.front();
    object.config.set("extruder", 2);
    ModelConfig &range = object.layer_config_ranges[{ 8., 12. }];
    range.set("extruder", 1);
    range.set("layer_height", 0.2);
    print.apply(model, config);
    print.apply(model, config);
    CHECK(print.validate().string == "");
    print.process();

    // No layer reaching into the range may be thicker than the fine nozzle can print.
    size_t thick_layers = 0;
    for (const Layer *layer : print.objects().front()->layers()) {
        if (layer->id() == 0)
            continue;
        CAPTURE(layer->print_z, layer->height);
        const double tool = layer->regions().empty() ? 0 : [&]() {
            for (const LayerRegion *region : layer->regions())
                if (! region->perimeters.entities.empty())
                    return region->region().config().outer_wall_filament_id.value;
            return 0;
        }();
        if (layer->slice_z > 8. && layer->slice_z < 12.) {
            CHECK(tool == 1);
            CHECK(layer->height == Catch::Approx(0.2));
        } else {
            CHECK(tool == 2);
            thick_layers += layer->height > 0.3;
        }
        // All layers end on the grid of the fine layers.
        const double lines = (layer->print_z - 0.24) / 0.2;
        CHECK(lines == Catch::Approx(std::round(lines)).margin(1e-3));
    }
    CHECK(thick_layers > 35);
}
