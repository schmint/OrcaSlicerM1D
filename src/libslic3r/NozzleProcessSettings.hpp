#pragma once

#include <string>
#include <utility>
#include <vector>

#include "PrintConfig.hpp"

namespace Slic3r {

// Orca: the process presets of the nozzles a tool changer carries besides the one the selected process preset is made
// for (profile_nozzle_diameter). The user picks one for each further nozzle diameter, or leaves the choice to
// PresetBundle::print_preset_for_nozzle(). The features a tool prints take their line widths and speeds from the preset
// of its nozzle, and the layers of the nozzle aim for the layer height of that preset. Values that the user set on an
// object, a part or a height range stay.
//
// The project keeps the choice in "nozzle_process_presets", one "<diameter>=<preset name>" entry per nozzle picked by
// hand. PresetBundle::full_config() hands the values of the presets to the print in "nozzle_process_settings", one entry
// per nozzle diameter as serialize() writes it.
struct NozzleProcessSettings
{
    struct Nozzle
    {
        double             diameter { 0. };
        DynamicPrintConfig config;
    };

    // The nozzles that have settings of their own.
    std::vector<Nozzle> nozzles;
    // The nozzle diameter of each filament, which feeds the tool of the same number.
    std::vector<double> filament_nozzles;

    // The region keys taken from the preset of a nozzle, by the filament option of the feature they belong to.
    static const std::vector<std::pair<std::string, std::vector<std::string>>> &feature_keys();

    // An entry of nozzle_process_settings: the values of `preset_config` for the nozzle `diameter`.
    static std::string serialize(double diameter, const DynamicPrintConfig &preset_config);
    // Reads nozzle_process_settings and nozzle_diameter of a full config.
    static NozzleProcessSettings from_config(const DynamicPrintConfig &full_config);

    bool empty() const { return nozzles.empty(); }
    // The values for a nozzle, nullptr if it has none of its own.
    const DynamicPrintConfig *for_nozzle(double diameter) const;
    // The values for the nozzle of a one based filament.
    const DynamicPrintConfig *for_filament(int filament_id) const;
    // The layer height of the preset for a nozzle, 0 if it has none of its own.
    double layer_height(double diameter) const;

    // The layers of `reference`, the smallest nozzle in use, which those of the larger nozzles are multiples of: the
    // layer height of the process preset made for `profile_nozzle`, or for a smaller reference nozzle the fraction of it
    // nearest to the layer height of the reference nozzle's own preset, or else to the layer height scaled to it.
    double base_layer_height(double reference, double profile_nozzle, double layer_height, double min_layer_height, double max_layer_height) const;
    // How many layers of `base_height` a nozzle at least as large as `reference` prints as one: as many as fit into the
    // layer height of its own preset, or else nozzle_layer_multiple().
    int layer_multiple(double nozzle, double reference, double base_height, double max_layer_height) const;
};

// The preset picked for a nozzle in the entries of nozzle_process_presets, empty if it is left to the automatic choice.
std::string nozzle_process_preset(const std::vector<std::string> &entries, double diameter);
// Picks a preset for a nozzle in the entries of nozzle_process_presets, or leaves it to the automatic choice if empty.
void set_nozzle_process_preset(std::vector<std::string> &entries, double diameter, const std::string &preset);

} // namespace Slic3r
