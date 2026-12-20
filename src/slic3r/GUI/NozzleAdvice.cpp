#include "NozzleAdvice.hpp"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <exception>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include <boost/filesystem/operations.hpp>
#include <boost/filesystem/path.hpp>
#include <boost/log/trivial.hpp>
#include <boost/system/error_code.hpp>
#include <boost/thread/thread.hpp>

#include <wx/colour.h>
#include <wx/dialog.h>
#include <wx/event.h>
#include <wx/gdicmn.h>
#include <wx/numformatter.h>
#include <wx/sizer.h>
#include <wx/string.h>

#include "libslic3r/AppConfig.hpp"
#include "libslic3r/Config.hpp"
#include "libslic3r/Exception.hpp"
#include "libslic3r/ExtrusionEntity.hpp"
#include "libslic3r/GCode/GCodeProcessor.hpp"
#include "libslic3r/IMEXHelpers.hpp"
#include "libslic3r/Layer.hpp"
#include "libslic3r/LifecycleEvents.hpp"
#include "libslic3r/Model.hpp"
#include "libslic3r/NozzleAdvisor.hpp"
#include "libslic3r/ObjectID.hpp"
#include "libslic3r/Point.hpp"
#include "libslic3r/Preset.hpp"
#include "libslic3r/PresetBundle.hpp"
#include "libslic3r/Print.hpp"
#include "libslic3r/PrintBase.hpp"
#include "libslic3r/PrintConfig.hpp"
#include "libslic3r/Slicing.hpp"
#include "libslic3r/Thread.hpp"
#include "libslic3r/Utils.hpp"
#include "libslic3r/libslic3r.h"

#include "GUI.hpp"
#include "GUI_App.hpp"
#include "GUI_ObjectList.hpp"
#include "GUI_Utils.hpp"
#include "I18N.hpp"
#include "NotificationManager.hpp"
#include "PartPlate.hpp"
#include "Plater.hpp"
#include "Tab.hpp"
#include "Widgets/Button.hpp"
#include "Widgets/DialogButtons.hpp"
#include "Widgets/Label.hpp"
#include "Widgets/RadioGroup.hpp"
#include "format.hpp"

namespace Slic3r { namespace GUI {

// Saving less than this is not worth another nozzle.
static constexpr double MIN_SAVED_SECONDS = 5. * 60.;
static constexpr double MIN_SAVED_SHARE   = 0.05;

// Tools of a multi-tool printer carry one nozzle each, so every one can have a diameter of its own. Behind a
// single nozzle all extruders share its diameter, and Bambu's dual extruder printers keep their own controls.
bool has_tool_nozzles(PresetBundle &bundle)
{
    const DynamicPrintConfig &config   = bundle.printers.get_edited_preset().config;
    const auto               *diameter = config.option<ConfigOptionFloats>("nozzle_diameter");
    return diameter != nullptr && diameter->size() > 1 && !bundle.is_bbl_vendor() && !config.opt_bool("single_extruder_multi_material");
}

std::string automatic_print_preset(PresetBundle &bundle, double nozzle)
{
    const Preset &selected = bundle.prints.get_edited_preset();
    if (!selected.is_system || bundle.prints.current_is_dirty())
        return {};
    return bundle.print_preset_for_nozzle(nozzle);
}

namespace {

// A tool for a proposal and what it still lacks.
struct Tool
{
    int  filament { 0 }; // one based
    bool needs_nozzle { false };
    bool needs_filament { false };
};

struct Advice
{
    NozzleProposal proposal;
    Tool           tool;
    double         seconds { 0. }; // print time of the plate with this proposal
    double         object_layer_height { 0. };
    std::string    print_preset; // the print preset the proposal switches to, see update_process_for_nozzles() of the plater
    bool           shown { false };
};

// Sizes the printer model is sold with, from small to large.
std::vector<double> nozzle_sizes(PresetBundle &bundle)
{
    std::vector<double> sizes;
    const std::string   model = bundle.printers.get_edited_preset().config.opt_string("printer_model");
    for (const Preset &preset : bundle.printers)
        if (preset.is_system && !model.empty() && preset.config.opt_string("printer_model") == model)
            if (const auto *diameters = preset.config.option<ConfigOptionFloats>("nozzle_diameter"); diameters != nullptr && !diameters->empty())
                sizes.push_back(diameters->values.front());
    std::sort(sizes.begin(), sizes.end());
    sizes.erase(std::unique(sizes.begin(), sizes.end(), [](double a, double b) { return std::abs(a - b) < EPSILON; }), sizes.end());
    return sizes;
}

std::string filament_type(PresetBundle &bundle, int filament)
{
    std::string type;
    if (Preset *preset = bundle.filaments.find_preset(bundle.filament_presets[filament - 1]))
        preset->get_filament_type(type);
    return type;
}

std::string filament_color(const PresetBundle &bundle, int filament)
{
    const auto *colors = bundle.project_config.option<ConfigOptionStrings>("filament_colour");
    return colors != nullptr && size_t(filament) <= colors->size() ? colors->values[filament - 1] : std::string();
}

// The tool to print with a nozzle of this size next to the tool `main`. Takes the one that is ready for it, otherwise one
// the plate does not use. The color only matters for what can be seen of the print.
// What `filament` lacks to print with `nozzle` in place of `main`. `visible` asks for the color as well.
Tool make_tool(PresetBundle &bundle, int filament, double nozzle, int main, bool visible)
{
    const std::vector<double> &nozzles = bundle.printers.get_edited_preset().config.option<ConfigOptionFloats>("nozzle_diameter")->values;
    Tool                       tool { filament };
    tool.needs_nozzle   = std::abs(nozzles[filament - 1] - nozzle) > EPSILON;
    tool.needs_filament = filament_type(bundle, filament) != filament_type(bundle, main) ||
                          (visible && filament_color(bundle, filament) != filament_color(bundle, main));
    return tool;
}

int tool_count(PresetBundle &bundle)
{
    return int(std::min(bundle.printers.get_edited_preset().config.option<ConfigOptionFloats>("nozzle_diameter")->size(), bundle.filament_presets.size()));
}

std::optional<Tool> find_tool(PresetBundle &bundle, double nozzle, int main, bool visible)
{
    const ToolChangeTimes changes(bundle.printers.get_edited_preset().config);

    std::optional<Tool> best;
    int                 best_rank = -1;
    for (int filament = 1; filament <= tool_count(bundle); ++filament) {
        if (filament == main)
            continue;
        const Tool tool = make_tool(bundle, filament, nozzle, main, visible);
        // A nozzle mounted already spares the user the exchange. Switching between the carriages of an IDEX is faster
        // than exchanging the tool of one of them.
        const int rank = (tool.needs_nozzle || tool.needs_filament ? 0 : 8) + (tool.needs_nozzle ? 0 : 4) +
                         (changes.same_carriage(filament - 1, main - 1) ? 0 : 2) + (tool.needs_filament ? 0 : 1);
        if (rank > best_rank) {
            best_rank = rank;
            best      = tool;
        }
    }
    return best;
}

// Layer height limits of a nozzle, from the printer's own profile for it.
std::pair<double, double> layer_height_limits(PresetBundle &bundle, double nozzle)
{
    const std::string model = bundle.printers.get_edited_preset().config.opt_string("printer_model");
    for (const Preset &preset : bundle.printers) {
        if (!preset.is_system || model.empty() || preset.config.opt_string("printer_model") != model)
            continue;
        const auto *diameters = preset.config.option<ConfigOptionFloats>("nozzle_diameter");
        const auto *lowest    = preset.config.option<ConfigOptionFloats>("min_layer_height");
        const auto *highest   = preset.config.option<ConfigOptionFloats>("max_layer_height");
        if (diameters && !diameters->empty() && std::abs(diameters->values.front() - nozzle) < EPSILON && lowest && !lowest->empty() && highest &&
            !highest->empty())
            return { lowest->values.front(), highest->values.front() };
    }
    return { 0.2 * nozzle, 0.75 * nozzle };
}

// The configuration the plate would be sliced with after equipping the tool. If the objects come to print with `nozzle`
// only, the print preset made for it takes over, which goes to `print_preset`. The presets are only changed meanwhile.
DynamicPrintConfig config_with_tool(PresetBundle &bundle, PartPlate &plate, const Tool &tool, double nozzle, int main, bool objects_move,
                                    std::string &print_preset)
{
    DynamicPrintConfig            &printer          = bundle.printers.get_edited_preset().config;
    DynamicPrintConfig            &process          = bundle.prints.get_edited_preset().config;
    const DynamicPrintConfig       printer_backup   = printer;
    const DynamicPrintConfig       process_backup   = process;
    const std::vector<std::string> filaments_backup = bundle.filament_presets;

    if (tool.needs_nozzle) {
        const auto [lowest, highest] = layer_height_limits(bundle, nozzle);
        const std::pair<const char *, double> changes[] = { { "nozzle_diameter", nozzle }, { "min_layer_height", lowest }, { "max_layer_height", highest } };
        for (const auto &[key, value] : changes)
            if (auto *values = printer.option<ConfigOptionFloats>(key); values != nullptr && size_t(tool.filament) <= values->size())
                values->values[tool.filament - 1] = value;
    }
    std::string &filament = bundle.filament_presets[tool.filament - 1];
    if (tool.needs_filament)
        filament = bundle.filament_presets[main - 1];
    if (tool.needs_nozzle || tool.needs_filament)
        filament = bundle.filament_preset_for_nozzle(filament, nozzle);
    print_preset.clear();
    if (objects_move)
        print_preset = automatic_print_preset(bundle, nozzle);
    if (const Preset *preset = print_preset.empty() ? nullptr : bundle.prints.find_preset(print_preset))
        process = preset->config;

    std::vector<int>       filament_maps = plate.get_real_filament_maps(bundle.project_config);
    std::vector<int>       volume_maps   = plate.get_filament_volume_maps();
    if (volume_maps.empty())
        volume_maps = bundle.get_default_nozzle_volume_types_for_filaments(filament_maps);
    DynamicPrintConfig config = bundle.full_config(false, filament_maps, volume_maps);
    config.apply(*plate.config());

    printer                 = printer_backup;
    process                 = process_backup;
    bundle.filament_presets = filaments_backup;
    return config;
}

wxString duration_text(double seconds)
{
    const int minutes = std::max(1, int(std::round(seconds / 60.)));
    if (minutes < 60)
        // TRN A duration in minutes.
        return format_wxstr(_L("%1% min"), minutes);
    // TRN A duration in hours and minutes.
    return format_wxstr(_L("%1% h %2% min"), minutes / 60, minutes % 60);
}

wxString diameter_text(double diameter) { return from_u8(format("%1%", std::round(diameter * 100.) / 100.)); }

// Heights in the same format as the nozzle summary of the sidebar.
wxString height_text(double height, int precision) { return wxNumberFormatter::ToString(height, precision); }

// Asks which tool a nozzle that none of them has goes into, or is in already without the printer settings knowing.
class ToolForNozzleDialog : public DPIDialog
{
public:
    ToolForNozzleDialog(wxWindow *parent, PresetBundle &bundle, double nozzle, int main, int proposed)
        : DPIDialog(parent, wxID_ANY, _L("Nozzle"), wxDefaultPosition, wxDefaultSize, wxCAPTION | wxCLOSE_BOX)
    {
        SetBackgroundColour(*wxWHITE);
        SetFont(Label::Body_14);

        const std::vector<double> &nozzles = bundle.printers.get_edited_preset().config.option<ConfigOptionFloats>("nozzle_diameter")->values;
        std::vector<wxString>      labels;
        for (int filament = 1; filament <= tool_count(bundle); ++filament) {
            if (filament == main)
                continue;
            m_tools.push_back(filament);
            // TRN %1% is a tool such as T3, %2% the diameter of its nozzle in millimeters and %3% the name of its filament.
            labels.push_back(format_wxstr(_L("%1%: %2% mm nozzle, %3%"), wxString::Format("T%d", filament), diameter_text(nozzles[filament - 1]),
                                          from_u8(bundle.filament_presets[filament - 1])));
        }

        auto *sizer   = new wxBoxSizer(wxVERTICAL);
        // TRN %1% is a nozzle diameter in millimeters.
        auto *heading = new Label(this, format_wxstr(_L("Which tool gets the %1% mm nozzle?"), diameter_text(nozzle)));
        heading->SetFont(Label::Head_14);
        sizer->Add(heading, 0, wxLEFT | wxRIGHT | wxTOP, FromDIP(20));
        // TRN %1% is the tool the plate prints with, such as T1.
        m_hint = new Label(this, format_wxstr(_L("Choose the tool you put the nozzle in, or the one it is in already. It gets the same filament as %1%."),
                                              wxString::Format("T%d", main)));
        // Wrapped before the dialog is fitted: a label that wraps itself only once laid out grows after the fit, which
        // on Windows pushes the buttons out of the dialog.
        m_hint->Wrap(FromDIP(420));
        sizer->Add(m_hint, 0, wxLEFT | wxRIGHT | wxTOP, FromDIP(20));

        m_choice = new RadioGroup(this, labels, wxVERTICAL);
        const auto proposed_it = std::find(m_tools.begin(), m_tools.end(), proposed);
        m_choice->SetSelection(proposed_it == m_tools.end() ? 0 : int(proposed_it - m_tools.begin()));
        sizer->Add(m_choice, 0, wxEXPAND | wxLEFT | wxRIGHT | wxTOP, FromDIP(20));

        auto *buttons = new DialogButtons(this, { "OK", "Cancel" });
        buttons->GetOK()->Bind(wxEVT_BUTTON, [this](wxCommandEvent &) { EndModal(wxID_OK); });
        buttons->GetCANCEL()->Bind(wxEVT_BUTTON, [this](wxCommandEvent &) { EndModal(wxID_CANCEL); });
        sizer->Add(buttons, 0, wxEXPAND | wxTOP, FromDIP(10));

        SetSizerAndFit(sizer);
        CenterOnParent();
        wxGetApp().UpdateDlgDarkUI(this);
    }

    // The one based filament slot of the chosen tool.
    int tool() const { return m_tools.empty() ? 0 : m_tools[size_t(std::max(0, m_choice->GetSelection()))]; }

protected:
    void on_dpi_changed(const wxRect &) override
    {
        m_hint->Wrap(FromDIP(420));
        GetSizer()->SetSizeHints(this);
        Refresh();
    }

private:
    Label           *m_hint { nullptr };
    RadioGroup      *m_choice { nullptr };
    std::vector<int> m_tools;
};

} // namespace

struct NozzleAdvice::Run
{
    ~Run() { stop(); }

    void stop()
    {
        canceled = true;
        if (trial)
            trial->cancel();
        if (thread.joinable())
            thread.join();
    }

    // Runs `work` in the background and then `done` on the main thread, unless the run was stopped meanwhile.
    void in_background(std::function<void()> work, std::function<void()> done)
    {
        if (thread.joinable())
            thread.join();
        thread = create_thread([this, work = std::move(work), done = std::move(done)]() {
            set_current_thread_name("nozzle_advice");
            name_tbb_thread_pool_threads_set_locale();
            try {
                work();
            } catch (const std::exception &ex) {
                // A proposal that cannot be sliced is none. Canceling ends up here as well.
                if (!canceled)
                    BOOST_LOG_TRIVIAL(warning) << "Nozzle advice: " << ex.what();
                failed = true;
            }
            if (!canceled)
                wxGetApp().CallAfter([alive = std::weak_ptr<bool>(this->alive), done]() {
                    if (!alive.expired())
                        done();
                });
        });
    }

    std::shared_ptr<bool>            alive { std::make_shared<bool>(true) };
    std::atomic<bool>                canceled { false };
    std::atomic<bool>                failed { false };
    boost::thread                    thread;

    int                              plate_index { -1 };
    Vec3d                            plate_origin { Vec3d::Zero() };
    int                              main_filament { 0 };
    double                           main_nozzle { 0. };
    double                           layer_height { 0. }; // of the objects, made for the main nozzle
    double                           seconds { 0. }; // print time without any change
    std::vector<ObjectCrossSections> objects;

    // Nozzle sizes to try, 0 if the proposal is out of the question.
    double                           coarse_infill_nozzle { 0. };
    double                           coarse_objects_nozzle { 0. };
    std::vector<double>              fine_nozzles; // the mounted ones first, each from large to small
    double                           fine_nozzle { 0. };
    std::vector<FineDetails>         coarse_details; // of each object, for the nozzle coarse_objects_nozzle
    std::vector<FineDetails>         fine_details;   // of each object, for the current nozzle

    std::vector<Advice>              advices;
    size_t                           current { 0 };
    std::unique_ptr<Print>           trial;
    GCodeProcessorResult             trial_result;
};

NozzleAdvice::NozzleAdvice(Plater *plater, NotificationManager &notifications) : m_plater(plater), m_notifications(notifications) {}

NozzleAdvice::~NozzleAdvice() = default;

void NozzleAdvice::reset()
{
    if (!m_run)
        return;
    m_run.reset();
    m_notifications.close_notification_of_type(NotificationType::NozzleAdvice);
}

void NozzleAdvice::reset_unless(int plate_index)
{
    if (m_run && m_run->plate_index != plate_index)
        reset();
}

void NozzleAdvice::start(PartPlate &plate, const GCodeProcessorResult &result)
{
    // Exporting a plate reports that it is finished once more.
    if (m_run && m_run->plate_index == plate.get_index())
        return;
    reset();
    PresetBundle &bundle = *wxGetApp().preset_bundle;
    if (!wxGetApp().app_config->get_bool("suggest_nozzles") || !has_tool_nozzles(bundle) || plate.fff_print() == nullptr)
        return;
    const Print              &print   = *plate.fff_print();
    if (print.objects().empty() || !print.is_step_done(psGCodeExport) || print.config().spiral_mode.value || print.config().print_sequence == PrintSequence::ByObject)
        return;
    // Two heads printing at the same time need the same nozzle.
    if (const std::string mode = plate.get_effective_imex_mode(); !mode.empty() && mode != kImexPrimaryMode)
        return;

    auto run           = std::make_unique<Run>();
    run->plate_index   = plate.get_index();
    run->plate_origin  = plate.get_origin();
    run->seconds       = result.print_statistics.modes[size_t(PrintEstimatedStatistics::ETimeMode::Normal)].time;
    run->main_filament = int(print.objects().front()->printing_extruders().front()) + 1;

    // Keep to plates printed by a single tool. Anything else is arranged by the user already.
    if (print.extruders() != std::vector<unsigned int>{ unsigned(run->main_filament - 1) } ||
        run->main_filament > int(bundle.filament_presets.size()))
        return;
    double top_of_infill = 0.;
    for (const PrintObject *object : print.objects()) {
        if (!nozzle_advice_possible(*object->model_object()) || object->has_support_material() || object->layers().empty())
            return;
        top_of_infill = std::max(top_of_infill, object->layers().back()->print_z);
        const ObjectID id = object->model_object()->id();
        if (std::none_of(run->objects.begin(), run->objects.end(), [id](const ObjectCrossSections &known) { return known.object_id == id; }))
            run->objects.push_back(object_cross_sections(*object));
    }
    run->main_nozzle  = print.config().nozzle_diameter.get_at(run->main_filament - 1);
    run->layer_height = print.objects().front()->config().layer_height.value;

    const std::vector<double> sizes = nozzle_sizes(bundle);
    const auto                mounted = [&bundle, &run](double size) {
        const std::optional<Tool> tool = find_tool(bundle, size, run->main_filament, false);
        return tool && !tool->needs_nozzle;
    };
    // A nozzle that is mounted already comes first, even more so if it is loaded with the same material, then the
    // largest one.
    double larger      = 0.;
    int    larger_tool = 0;
    int    larger_rank = -1;
    for (double size : sizes)
        if (size > run->main_nozzle + EPSILON)
            if (const std::optional<Tool> tool = find_tool(bundle, size, run->main_filament, false)) {
                const int rank = (tool->needs_nozzle ? 0 : 2) + (tool->needs_filament ? 0 : 1);
                if (rank >= larger_rank) {
                    larger      = size;
                    larger_tool = tool->filament;
                    larger_rank = rank;
                }
            }
    // The mounted nozzles are tried first, each group from large to small.
    for (bool mounted_group : { true, false })
        for (auto size = sizes.rbegin(); size != sizes.rend(); ++size)
            if (*size < run->main_nozzle - EPSILON && mounted(*size) == mounted_group)
                run->fine_nozzles.push_back(*size);

    if (larger > 0. && run->seconds > MIN_SAVED_SECONDS) {
        // The infill has to take long enough to make up for the tool changes, two for every layer the larger nozzle prints.
        double infill_seconds = 0.;
        for (const GCodeProcessorResult::MoveVertex &move : result.moves)
            if (move.type == EMoveType::Extrude && move.extrusion_role == erInternalInfill)
                infill_seconds += move.time[size_t(PrintEstimatedStatistics::ETimeMode::Normal)];
        const double layer_height   = run->layer_height;
        const double infill_height  = nozzle_layer_multiple(larger, run->main_nozzle, layer_height, layer_height_limits(bundle, larger).second) * layer_height;
        // Both tools stay mounted on their own carriages, or they are fetched from the dock every time.
        const ToolChangeTimes changes(print.config());
        const int             main = run->main_filament - 1, other = larger_tool - 1;
        const int             mounted        = changes.same_carriage(main, other) ? -1 : changes.mounted_after(other, changes.mounted_after(main, -1));
        const double          change_seconds = top_of_infill / infill_height * (changes.seconds(main, mounted) + changes.seconds(other, mounted));
        if (0.75 * infill_seconds - change_seconds > MIN_SAVED_SECONDS)
            run->coarse_infill_nozzle = larger;
        run->coarse_objects_nozzle = larger;
    }

    m_run = std::move(run);
    m_run->in_background(
        [run = m_run.get()]() {
            const auto throw_if_canceled = [run]() {
                if (run->canceled)
                    throw CanceledException();
            };
            const auto examine = [run, &throw_if_canceled](double nozzle) {
                std::vector<FineDetails> details;
                for (const ObjectCrossSections &object : run->objects)
                    details.push_back(find_fine_details(object, nozzle, throw_if_canceled));
                return details;
            };
            const auto none = [](const std::vector<FineDetails> &details) {
                return std::all_of(details.begin(), details.end(), [](const FineDetails &object) { return object.empty(); });
            };
            if (run->coarse_objects_nozzle > 0.)
                run->coarse_details = examine(run->coarse_objects_nozzle);
            if (!run->fine_nozzles.empty())
                run->fine_details = examine(run->main_nozzle);
            // The first nozzle that prints all the details, or else the smallest one.
            if (!none(run->fine_details)) {
                for (double nozzle : run->fine_nozzles)
                    if (none(examine(nozzle))) {
                        run->fine_nozzle = nozzle;
                        break;
                    }
                if (run->fine_nozzle == 0.)
                    run->fine_nozzle = *std::min_element(run->fine_nozzles.begin(), run->fine_nozzles.end());
            }
        },
        [this]() {
            PresetBundle &bundle       = *wxGetApp().preset_bundle;
            Run          &run          = *m_run;
            const double  layer_height = run.layer_height;
            const double  first_layer  = bundle.prints.get_edited_preset().config.opt_float("initial_layer_print_height");

            auto propose = [&](NozzleProposal::Kind kind, double nozzle, const std::vector<FineDetails> *details) {
                const std::optional<Tool> tool = find_tool(bundle, nozzle, run.main_filament, kind != NozzleProposal::Kind::CoarseInfill);
                if (!tool)
                    return;
                Advice advice;
                advice.tool                     = *tool;
                advice.proposal.kind            = kind;
                advice.proposal.nozzle_diameter = nozzle;
                advice.proposal.filament        = tool->filament;
                // The layers between the details, which the details have to line up with.
                double rest_layer_height = layer_height;
                if (kind == NozzleProposal::Kind::CoarseObjects) {
                    advice.proposal.detail_filament     = run.main_filament;
                    advice.proposal.detail_layer_height = layer_height;
                    rest_layer_height *= nozzle_layer_multiple(nozzle, run.main_nozzle, layer_height, layer_height_limits(bundle, nozzle).second);
                } else if (kind == NozzleProposal::Kind::FineDetails) {
                    const auto [lowest, highest]        = layer_height_limits(bundle, nozzle);
                    advice.proposal.detail_filament     = tool->filament;
                    advice.proposal.detail_layer_height = detail_layer_height(layer_height, nozzle, lowest, highest);
                    if (advice.proposal.detail_layer_height == 0.)
                        return;
                }
                double height = 0., detail_height = 0.;
                for (size_t i = 0; i < run.objects.size(); ++i) {
                    NozzleProposal::ObjectChange change { run.objects[i].object_id, {} };
                    const double                 object_height = run.objects[i].sections.back().top;
                    if (details != nullptr)
                        change.detail_ranges = align_detail_ranges((*details)[i].ranges, object_height, first_layer, rest_layer_height,
                                                                   kind == NozzleProposal::Kind::CoarseObjects);
                    height += object_height;
                    for (const t_layer_height_range &range : change.detail_ranges)
                        detail_height += range.second - range.first;
                    if (kind != NozzleProposal::Kind::FineDetails || !change.detail_ranges.empty())
                        advice.proposal.objects.push_back(std::move(change));
                }
                // With details nearly everywhere there is little left for the larger nozzle.
                if (advice.proposal.objects.empty() || (kind == NozzleProposal::Kind::CoarseObjects && detail_height > 0.7 * height))
                    return;
                run.advices.push_back(std::move(advice));
            };

            if (!run.failed) {
                if (run.coarse_infill_nozzle > 0.)
                    propose(NozzleProposal::Kind::CoarseInfill, run.coarse_infill_nozzle, nullptr);
                if (run.coarse_objects_nozzle > 0.)
                    propose(NozzleProposal::Kind::CoarseObjects, run.coarse_objects_nozzle, &run.coarse_details);
                if (run.fine_nozzle > 0.)
                    propose(NozzleProposal::Kind::FineDetails, run.fine_nozzle, &run.fine_details);
            }
            run.objects.clear();
            next_trial();
        });
}

void NozzleAdvice::next_trial()
{
    Run &run = *m_run;
    run.trial.reset();
    run.trial_result.reset();
    run.failed = false;
    if (run.current >= run.advices.size()) {
        if (std::none_of(run.advices.begin(), run.advices.end(), [](const Advice &advice) { return advice.shown; }))
            m_notifications.push_notification(NotificationType::NozzleAdvice, NotificationManager::NotificationLevel::RegularNotificationLevel,
                                              _u8L("Nozzle check: no other nozzle is worth it for this plate."));
        return;
    }

    Advice       &advice = run.advices[run.current];
    PartPlate    *plate  = m_plater->get_partplate_list().get_plate(run.plate_index);
    if (plate == nullptr)
        return;
    // Print::apply() creates the objects of the print, which is only allowed on the main thread.
    Model model = m_plater->model();
    advice.proposal.apply_to(model);
    run.trial = std::make_unique<Print>();
    run.trial->set_status_silent();
    run.trial->set_plate_index(run.plate_index);
    run.trial->set_plate_origin(run.plate_origin);
    run.trial->apply(model, config_with_tool(*wxGetApp().preset_bundle, *plate, advice.tool, advice.proposal.nozzle_diameter, run.main_filament,
                                             advice.proposal.kind == NozzleProposal::Kind::CoarseObjects, advice.print_preset));

    m_run->in_background(
        [run = m_run.get()]() {
            const ScopedLifecycleMute mute;
            if (const StringObjectException error = run->trial->validate(); !error.string.empty())
                throw RuntimeError(error.string);
            run->trial->process();
            const boost::filesystem::path path = boost::filesystem::temp_directory_path() /
                                                 boost::filesystem::unique_path("orca_nozzle_advice_%%%%-%%%%.gcode");
            ScopeGuard remove_file([&path]() {
                boost::system::error_code ec;
                boost::filesystem::remove(path, ec);
            });
            run->trial->export_gcode(path.string(), &run->trial_result);
        },
        [this]() { finish_trial(); });
}

void NozzleAdvice::finish_trial()
{
    Run    &run    = *m_run;
    Advice &advice = run.advices[run.current];
    if (!run.failed) {
        advice.seconds             = run.trial_result.print_statistics.modes[size_t(PrintEstimatedStatistics::ETimeMode::Normal)].time;
        advice.object_layer_height = run.trial->objects().front()->config().layer_height.value;
        const double saved         = run.seconds - advice.seconds;
        const bool   worth_it      = saved > std::max(MIN_SAVED_SECONDS, MIN_SAVED_SHARE * run.seconds);
        BOOST_LOG_TRIVIAL(info) << "Nozzle advice: proposal " << int(advice.proposal.kind) << " with " << advice.proposal.nozzle_diameter << " mm takes "
                                << advice.seconds << " s instead of " << run.seconds << " s";

        const wxString nozzle = diameter_text(advice.proposal.nozzle_diameter);
        const wxString tool   = wxString::Format("T%d", advice.tool.filament);
        wxString       text;
        switch (advice.proposal.kind) {
        case NozzleProposal::Kind::CoarseInfill:
            if (worth_it)
                // TRN %1% is a nozzle diameter in millimeters, %2% a tool such as T2 and %3% a duration.
                text = format_wxstr(_L("Printing the infill with a %1% mm nozzle (%2%) saves about %3%."), nozzle, tool, duration_text(saved));
            break;
        case NozzleProposal::Kind::CoarseObjects: {
            if (!worth_it)
                break;
            const bool has_details = std::any_of(advice.proposal.objects.begin(), advice.proposal.objects.end(),
                                                 [](const NozzleProposal::ObjectChange &change) { return !change.detail_ranges.empty(); });
            if (has_details)
                // TRN %1% is a nozzle diameter in millimeters, %2% a tool such as T2, %3% the nozzle diameter for the details and %4% a duration.
                text = format_wxstr(_L("Printing with a %1% mm nozzle (%2%) and only the fine details with %3% mm saves about %4%."), nozzle, tool,
                                    diameter_text(run.main_nozzle), duration_text(saved));
            else
                // TRN %1% is a nozzle diameter in millimeters, %2% a tool such as T2 and %3% a duration.
                text = format_wxstr(_L("Printing with a %1% mm nozzle (%2%) saves about %3%."), nozzle, tool, duration_text(saved));
            // TRN %1% is a layer height in millimeters.
            text += "\n" + format_wxstr(_L("The surface gets coarser, with layers of %1% mm."), height_text(advice.object_layer_height, 2));
            break;
        }
        case NozzleProposal::Kind::FineDetails: {
            const t_layer_height_range &range = advice.proposal.objects.front().detail_ranges.front();
            // TRN %1% and %2% are heights above the print bed in millimeters.
            text = format_wxstr(_L("Fine details such as lettering or small holes found, for example between %1% and %2% mm height."),
                                height_text(range.first, 1), height_text(range.second, 1));
            text += "\n";
            if (saved < 0.)
                // TRN %1% is a nozzle diameter in millimeters, %2% a tool such as T3 and %3% a duration.
                text += format_wxstr(_L("A %1% mm nozzle (%2%) prints them more cleanly and takes about %3% longer."), nozzle, tool, duration_text(-saved));
            else
                // TRN %1% is a nozzle diameter in millimeters, %2% a tool such as T3.
                text += format_wxstr(_L("A %1% mm nozzle (%2%) prints them more cleanly."), nozzle, tool);
            break;
        }
        }

        if (!text.empty()) {
            // Applying copies the filament and its color from the main tool, in the variant for the nozzle.
            const wxString main_tool = wxString::Format("T%d", run.main_filament);
            if (advice.tool.needs_nozzle)
                // TRN %1% is a nozzle diameter in millimeters. Applying asks which tool the nozzle goes into.
                text += "\n" + format_wxstr(_L("No tool has a %1% mm nozzle yet. When you apply, you choose the tool for it."), nozzle);
            else if (advice.tool.needs_filament)
                // TRN %1% is a tool such as T2 and %2% the tool the plate prints with, such as T1.
                text += "\n" + format_wxstr(_L("%1% needs the same filament as %2% for it."), tool, main_tool);
            if (!advice.print_preset.empty())
                // TRN %1% is the name of a process preset.
                text += "\n" + format_wxstr(_L("The process preset changes to \"%1%\"."), from_u8(advice.print_preset));
            advice.shown = true;
            m_notifications.push_nozzle_advice_notification(into_u8(text), _u8L("Apply"), [this, index = run.current](wxEvtHandler *) {
                // Accepting closes the notification that is just being drawn.
                wxGetApp().CallAfter([this, index, alive = std::weak_ptr<bool>(m_run ? m_run->alive : nullptr)]() {
                    if (!alive.expired())
                        accept(index);
                });
                return false;
            });
        }
    }
    ++run.current;
    next_trial();
}

void NozzleAdvice::accept(size_t index)
{
    Advice       advice = m_run->advices[index];
    const int    main   = m_run->main_filament;

    PresetBundle &bundle = *wxGetApp().preset_bundle;
    // A nozzle that no tool has needs the user to say where it goes. Canceling keeps the advice shown.
    if (advice.tool.needs_nozzle) {
        ToolForNozzleDialog dialog(m_plater, bundle, advice.proposal.nozzle_diameter, main, advice.tool.filament);
        if (dialog.ShowModal() != wxID_OK || dialog.tool() == 0)
            return;
        advice.tool = make_tool(bundle, dialog.tool(), advice.proposal.nozzle_diameter, main,
                                advice.proposal.kind != NozzleProposal::Kind::CoarseInfill);
        advice.proposal.filament = advice.tool.filament;
        if (advice.proposal.kind == NozzleProposal::Kind::FineDetails)
            advice.proposal.detail_filament = advice.tool.filament;
    }
    reset();

    const size_t tool = size_t(advice.tool.filament - 1);
    m_plater->take_snapshot("Apply nozzle proposal");
    if (advice.tool.needs_filament) {
        bundle.set_filament_preset(tool, bundle.filament_presets[main - 1]);
        auto *colors = bundle.project_config.option<ConfigOptionStrings>("filament_colour");
        if (colors != nullptr && std::max(tool, size_t(main - 1)) < colors->size())
            colors->values[tool] = colors->values[main - 1];
    }
    if (advice.tool.needs_nozzle)
        if (Tab *printer_tab = wxGetApp().get_tab(Preset::TYPE_PRINTER)) {
            DynamicPrintConfig printer = bundle.printers.get_edited_preset().config;
            printer.option<ConfigOptionFloats>("nozzle_diameter")->values[tool] = advice.proposal.nozzle_diameter;
            printer_tab->load_config(printer);
        }
    if (advice.tool.needs_nozzle || advice.tool.needs_filament)
        m_plater->sidebar().on_tool_nozzle_changed(tool);

    // The process preset the proposal was sliced with, chosen right away, so that switching to it later does not
    // cancel the slicing below.
    if (!advice.print_preset.empty() && automatic_print_preset(bundle, advice.proposal.nozzle_diameter) == advice.print_preset)
        if (Tab *print_tab = wxGetApp().get_tab(Preset::TYPE_PRINT))
            print_tab->select_preset(advice.print_preset);

    advice.proposal.apply_to(m_plater->model());
    wxGetApp().obj_list()->reload_all_plates();
    m_plater->update();
    // The preview the proposal was accepted in is empty now. Sliced after the process preset that follows the nozzles
    // is switched to, which update() has queued.
    wxGetApp().CallAfter([plater = m_plater]() {
        if (plater->is_preview_shown())
            plater->reslice();
    });
}

}} // namespace Slic3r::GUI
