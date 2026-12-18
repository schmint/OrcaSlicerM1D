#pragma once

#include <cstddef>
#include <memory>
#include <string>

namespace Slic3r {

class PresetBundle;
struct GCodeProcessorResult;

namespace GUI {

class NotificationManager;
class PartPlate;
class Plater;

// Whether every tool of the printer has a nozzle of its own, which the user can exchange. Filament slot n feeds tool n.
bool has_tool_nozzles(PresetBundle &bundle);

// The print preset that replaces the selected one when the objects come to print with a nozzle of `nozzle` (see
// PresetBundle::print_preset_for_nozzle()). Empty if the selected preset stays, because the user changed it or made it.
std::string automatic_print_preset(PresetBundle &bundle, double nozzle);

// Looks for a better use of the nozzles of a tool changer once a plate is sliced, see libslic3r/NozzleAdvisor.hpp.
// Every proposal is sliced in the background to learn how long it would really take, and only those worth it are shown as
// notifications. Nothing is changed unless the user accepts one.
class NozzleAdvice
{
public:
    NozzleAdvice(Plater *plater, NotificationManager &notifications);
    ~NozzleAdvice();

    // Examines the plate that was just sliced.
    void start(PartPlate &plate, const GCodeProcessorResult &result);
    // Stops the examination and takes the proposals back, because the plate they were made for has changed.
    void reset();
    // The same if another plate than this one was examined.
    void reset_unless(int plate_index);

private:
    struct Run;

    void next_trial();
    void finish_trial();
    void accept(size_t proposal);

    Plater              *m_plater;
    NotificationManager &m_notifications;
    std::unique_ptr<Run> m_run;
};

} // namespace GUI
} // namespace Slic3r
