#pragma once

#include <cstddef>
#include <map>
#include <string>
#include <vector>

#include <wx/panel.h>
#include <wx/string.h>

class ComboBox;
class Label;
class wxFlexGridSizer;

namespace Slic3r { namespace GUI {

// Orca: below the process preset of a tool changer whose tools carry nozzles of their own, one row for each nozzle
// diameter: its process preset next to it, and how it prints. The nozzle the process preset is made for shows that
// preset, and choosing there switches it. The other nozzles show the process preset of their own, which the project
// keeps (see libslic3r/NozzleProcessSettings.hpp). There is one, in the process tab.
class NozzleProcessPanel : public wxPanel
{
public:
    explicit NozzleProcessPanel(wxWindow *parent);
    ~NozzleProcessPanel() override;

    static NozzleProcessPanel *get() { return s_instance; }

    // Shows a row for each nozzle diameter of `summaries`, which says how it prints. Empty hides the panel.
    void update(const std::map<double, wxString> &summaries);
    void msw_rescale();

private:
    // Which process preset a nozzle prints with.
    enum class Source { None, Main, Own };

    struct Row
    {
        double                   nozzle { 0. };
        Source                   source { Source::None };
        Label                   *title { nullptr };
        ComboBox                *preset { nullptr }; // unless the source is None
        Label                   *summary { nullptr };
        std::vector<std::string> names; // of the presets in the combo, for Own after the automatic choice
    };

    void rebuild(const std::vector<double> &nozzles, const std::vector<Source> &sources);
    void fill_presets(Row &row);
    void on_preset_selected(double nozzle, int selection);

    static NozzleProcessPanel *s_instance;

    wxFlexGridSizer *m_grid { nullptr };
    std::vector<Row> m_rows;
    bool             m_updating { false };
};

}} // namespace Slic3r::GUI
