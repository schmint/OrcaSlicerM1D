#include "NozzleProcessPanel.hpp"

#include <algorithm>
#include <cmath>

#include <wx/colour.h>
#include <wx/event.h>
#include <wx/gdicmn.h>
#include <wx/sizer.h>
#include <wx/window.h>

#include "libslic3r/Config.hpp"
#include "libslic3r/LocalesUtils.hpp"
#include "libslic3r/NozzleProcessSettings.hpp"
#include "libslic3r/Preset.hpp"
#include "libslic3r/PresetBundle.hpp"
#include "libslic3r/libslic3r.h"

#include "GUI.hpp"
#include "GUI_App.hpp"
#include "I18N.hpp"
#include "Plater.hpp"
#include "format.hpp"
#include "Widgets/ComboBox.hpp"
#include "Widgets/Label.hpp"
#include "Widgets/StateColor.hpp"

namespace Slic3r { namespace GUI {

NozzleProcessPanel *NozzleProcessPanel::s_instance = nullptr;

NozzleProcessPanel::NozzleProcessPanel(wxWindow *parent) : wxPanel(parent, wxID_ANY)
{
    s_instance = this;
    SetBackgroundColour(*wxWHITE);
    m_grid = new wxFlexGridSizer(2, FromDIP(4), FromDIP(8));
    m_grid->AddGrowableCol(1, 1);
    auto *sizer = new wxBoxSizer(wxVERTICAL);
    sizer->Add(m_grid, 0, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, FromDIP(10));
    SetSizer(sizer);
    Hide();
}

NozzleProcessPanel::~NozzleProcessPanel()
{
    if (s_instance == this)
        s_instance = nullptr;
}

void NozzleProcessPanel::update(const std::map<double, wxString> &summaries)
{
    if (summaries.empty()) {
        if (IsShown()) {
            Hide();
            GetParent()->Layout();
        }
        return;
    }
    std::vector<double> nozzles;
    for (const auto &summary : summaries)
        nozzles.push_back(summary.first);
    const std::vector<double> further = wxGetApp().preset_bundle->further_nozzles();

    bool same = nozzles.size() == m_rows.size();
    for (size_t i = 0; same && i < nozzles.size(); ++i)
        same = std::abs(m_rows[i].nozzle - nozzles[i]) < EPSILON &&
               (m_rows[i].preset != nullptr) ==
                   std::any_of(further.begin(), further.end(), [&](double nozzle) { return std::abs(nozzle - nozzles[i]) < EPSILON; });
    if (!same)
        rebuild(nozzles, further);

    m_updating = true;
    for (Row &row : m_rows) {
        row.summary->SetLabelText(summaries.at(row.nozzle));
        if (row.preset != nullptr)
            fill_presets(row);
    }
    m_updating = false;
    Show();
    Layout();
    for (wxWindow *window = GetParent(); window != nullptr && window != wxGetTopLevelParent(this); window = window->GetParent())
        window->Layout();
}

void NozzleProcessPanel::rebuild(const std::vector<double> &nozzles, const std::vector<double> &further)
{
    m_grid->Clear(true);
    m_rows.clear();
    const wxColour title_color   = StateColor::darkModeColorFor(wxColour("#363636"));
    const wxColour summary_color = StateColor::darkModeColorFor(wxColour("#6B6B6B"));
    for (double nozzle : nozzles) {
        Row row;
        row.nozzle = nozzle;
        // TRN %1% is a nozzle diameter in millimeters.
        row.title = new Label(this, Label::Body_12.Bold(), format_wxstr(_L("%1% mm nozzle"), float_to_string_decimal_point(nozzle)));
        row.title->SetForegroundColour(title_color);
        row.summary = new Label(this, Label::Body_11);
        row.summary->SetForegroundColour(summary_color);
        if (std::any_of(further.begin(), further.end(), [nozzle](double other) { return std::abs(other - nozzle) < EPSILON; })) {
            row.preset = new ComboBox(this, wxID_ANY, wxEmptyString, wxDefaultPosition, wxDefaultSize, 0, nullptr, wxCB_READONLY);
            row.preset->SetFont(Label::Body_12);
            row.preset->GetDropDown().SetFont(Label::Body_12);
            row.preset->GetDropDown().SetUseContentWidth(true);
            row.preset->SetToolTip(_L("The process preset for the features this nozzle prints: their line widths and speeds, and the layer height it aims for."));
            row.preset->Bind(wxEVT_COMBOBOX, [this, nozzle](wxCommandEvent &evt) {
                if (!m_updating)
                    CallAfter([this, nozzle, selection = evt.GetSelection()]() { on_preset_selected(nozzle, selection); });
            });
            m_grid->Add(row.title, 0, wxALIGN_CENTER_VERTICAL);
            m_grid->Add(row.preset, 1, wxEXPAND);
            m_grid->AddSpacer(0);
            m_grid->Add(row.summary, 0, wxALIGN_CENTER_VERTICAL);
        } else {
            m_grid->Add(row.title, 0, wxALIGN_CENTER_VERTICAL);
            m_grid->Add(row.summary, 0, wxALIGN_CENTER_VERTICAL);
        }
        m_rows.push_back(row);
    }
    wxGetApp().UpdateDarkUI(this);
}

void NozzleProcessPanel::fill_presets(Row &row)
{
    PresetBundle &bundle = *wxGetApp().preset_bundle;
    row.names.clear();
    for (const Preset &preset : bundle.prints) {
        const auto *profile_nozzle = preset.config.option<ConfigOptionFloat>("profile_nozzle_diameter");
        if (preset.is_visible && preset.is_compatible && !preset.is_default && profile_nozzle != nullptr &&
            std::abs(profile_nozzle->value - row.nozzle) < EPSILON)
            row.names.push_back(preset.name);
    }
    const std::string automatic = bundle.print_preset_for_nozzle(row.nozzle);
    std::vector<wxString> items;
    // TRN %1% is the name of the process preset chosen without being asked.
    items.push_back(automatic.empty() ? _L("Automatic") : format_wxstr(_L("Automatic (%1%)"), from_u8(automatic)));
    for (const std::string &name : row.names)
        items.push_back(from_u8(name));

    bool same = row.preset->GetCount() == items.size();
    for (size_t i = 0; same && i < items.size(); ++i)
        same = row.preset->GetString(i) == items[i];
    if (!same) {
        row.preset->Clear();
        for (const wxString &item : items)
            row.preset->Append(item);
    }
    const auto       *picked   = bundle.project_config.option<ConfigOptionStrings>("nozzle_process_presets");
    const std::string selected = picked != nullptr ? nozzle_process_preset(picked->values, row.nozzle) : std::string();
    const auto        it       = std::find(row.names.begin(), row.names.end(), selected);
    row.preset->SetSelection(selected.empty() || it == row.names.end() ? 0 : int(it - row.names.begin()) + 1);
}

void NozzleProcessPanel::on_preset_selected(double nozzle, int selection)
{
    const auto row = std::find_if(m_rows.begin(), m_rows.end(), [nozzle](const Row &row) { return std::abs(row.nozzle - nozzle) < EPSILON; });
    if (row == m_rows.end() || selection < 0 || size_t(selection) > row->names.size())
        return;
    PresetBundle &bundle = *wxGetApp().preset_bundle;
    auto         *picked = bundle.project_config.option<ConfigOptionStrings>("nozzle_process_presets", true);
    set_nozzle_process_preset(picked->values, nozzle, selection == 0 ? std::string() : row->names[size_t(selection) - 1]);
    if (Plater *plater = wxGetApp().plater()) {
        plater->set_plater_dirty(true);
        plater->on_config_change(bundle.full_config());
        plater->sidebar().update_nozzle_summary();
    }
}

void NozzleProcessPanel::msw_rescale()
{
    for (Row &row : m_rows)
        if (row.preset != nullptr)
            row.preset->Rescale();
    Layout();
}

}} // namespace Slic3r::GUI
