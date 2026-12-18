#include "NozzleProcessSettings.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <sstream>

#include "Config.hpp"
#include "LocalesUtils.hpp"
#include "Slicing.hpp"
#include "libslic3r.h"

namespace Slic3r {

const std::vector<std::pair<std::string, std::vector<std::string>>> &NozzleProcessSettings::feature_keys()
{
    static const std::vector<std::pair<std::string, std::vector<std::string>>> keys {
        { "outer_wall_filament_id",
          { "outer_wall_line_width", "outer_wall_speed", "small_perimeter_speed", "overhang_1_4_speed", "overhang_2_4_speed",
            "overhang_3_4_speed", "overhang_4_4_speed" } },
        { "inner_wall_filament_id", { "inner_wall_line_width", "inner_wall_speed" } },
        // Infill combined over several layers aims for the layer height of its nozzle.
        { "sparse_infill_filament_id", { "sparse_infill_line_width", "sparse_infill_speed", "infill_combination_max_layer_height" } },
        { "internal_solid_filament_id",
          { "internal_solid_infill_line_width", "internal_solid_infill_speed", "gap_infill_speed", "bridge_speed", "internal_bridge_speed" } },
        { "top_surface_filament_id", { "top_surface_line_width", "top_surface_speed" } },
    };
    return keys;
}

std::string NozzleProcessSettings::serialize(double diameter, const DynamicPrintConfig &preset_config)
{
    std::ostringstream out;
    out << float_to_string_decimal_point(diameter);
    const auto add = [&out, &preset_config](const std::string &key) {
        if (preset_config.has(key))
            out << '\n' << key << " = " << preset_config.opt_serialize(key);
    };
    add("layer_height");
    for (const auto &[filament_key, keys] : feature_keys())
        for (const std::string &key : keys)
            if (key != "infill_combination_max_layer_height")
                add(key);
    return out.str();
}

NozzleProcessSettings NozzleProcessSettings::from_config(const DynamicPrintConfig &full_config)
{
    NozzleProcessSettings out;
    if (const auto *nozzles = full_config.option<ConfigOptionFloats>("nozzle_diameter"))
        out.filament_nozzles = nozzles->values;
    const auto *entries = full_config.option<ConfigOptionStrings>("nozzle_process_settings");
    if (entries == nullptr)
        return out;
    for (const std::string &entry : entries->values) {
        std::istringstream in(entry);
        std::string        line;
        if (! std::getline(in, line))
            continue;
        Nozzle nozzle;
        nozzle.diameter = string_to_double_decimal_point(line);
        if (nozzle.diameter <= 0.)
            continue;
        ConfigSubstitutionContext substitutions(ForwardCompatibilitySubstitutionRule::EnableSilent);
        while (std::getline(in, line)) {
            const size_t separator = line.find(" = ");
            if (separator != std::string::npos)
                nozzle.config.set_deserialize_nothrow(line.substr(0, separator), line.substr(separator + 3), substitutions);
        }
        if (nozzle.config.has("layer_height"))
            nozzle.config.set_key_value("infill_combination_max_layer_height",
                                        new ConfigOptionFloatOrPercent(nozzle.config.opt_float("layer_height"), false));
        out.nozzles.push_back(std::move(nozzle));
    }
    return out;
}

const DynamicPrintConfig *NozzleProcessSettings::for_nozzle(double diameter) const
{
    const auto it = std::find_if(nozzles.begin(), nozzles.end(), [diameter](const Nozzle &nozzle) { return std::abs(nozzle.diameter - diameter) < EPSILON; });
    return it != nozzles.end() ? &it->config : nullptr;
}

const DynamicPrintConfig *NozzleProcessSettings::for_filament(int filament_id) const
{
    return filament_id > 0 && size_t(filament_id) <= filament_nozzles.size() ? for_nozzle(filament_nozzles[filament_id - 1]) : nullptr;
}

double NozzleProcessSettings::layer_height(double diameter) const
{
    const DynamicPrintConfig *config = for_nozzle(diameter);
    return config != nullptr && config->has("layer_height") ? config->opt_float("layer_height") : 0.;
}

double NozzleProcessSettings::base_layer_height(double reference, double profile_nozzle, double layer_height, double min_layer_height,
                                                double max_layer_height) const
{
    const double own = this->layer_height(reference);
    if (own <= 0. || reference > profile_nozzle - EPSILON || layer_height < EPSILON)
        return nozzle_layer_height(reference, profile_nozzle, layer_height, min_layer_height, max_layer_height);
    return layer_height_fraction(layer_height, own, min_layer_height, max_layer_height > 0. ? max_layer_height : 0.75 * reference);
}

int NozzleProcessSettings::layer_multiple(double nozzle, double reference, double base_height, double max_layer_height) const
{
    const double own = this->layer_height(nozzle);
    if (own <= 0. || base_height < EPSILON || std::abs(nozzle - reference) < EPSILON)
        return nozzle_layer_multiple(nozzle, reference, base_height, max_layer_height);
    if (max_layer_height <= 0.)
        max_layer_height = 0.75 * nozzle;
    return std::max(1, int(std::min(own, max_layer_height) / base_height + EPSILON));
}

// The diameter of an entry of nozzle_process_presets, which starts with it.
static bool entry_is_for(const std::string &entry, double diameter)
{
    const size_t separator = entry.find('=');
    return separator != std::string::npos && std::abs(string_to_double_decimal_point(entry.substr(0, separator)) - diameter) < EPSILON;
}

std::string nozzle_process_preset(const std::vector<std::string> &entries, double diameter)
{
    for (const std::string &entry : entries)
        if (entry_is_for(entry, diameter))
            return entry.substr(entry.find('=') + 1);
    return {};
}

void set_nozzle_process_preset(std::vector<std::string> &entries, double diameter, const std::string &preset)
{
    entries.erase(std::remove_if(entries.begin(), entries.end(), [diameter](const std::string &entry) { return entry_is_for(entry, diameter); }),
                  entries.end());
    if (! preset.empty())
        entries.push_back(float_to_string_decimal_point(diameter) + "=" + preset);
}

} // namespace Slic3r
