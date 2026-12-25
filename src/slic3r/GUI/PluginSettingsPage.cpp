#include "PluginSettingsPage.hpp"

#include "ConfigValueFormatter.hpp"
#include "GUI.hpp"
#include "GUI_App.hpp"
#include "I18N.hpp"
#include "Plater.hpp"
#include "Widgets/CheckBox.hpp"
#include "Widgets/Label.hpp"
#include "libslic3r/Preset.hpp"

namespace Slic3r {
namespace GUI {

PluginOptionsGroup::PluginOptionsGroup(wxWindow* parent, const wxString& title, const wxString& icon, PluginSettingsPtr settings,
                                       std::shared_ptr<PluginSettingsConfig> values, DynamicPrintConfig* preset)
    : ConfigOptionsGroup(parent, title, icon, values.get(), true)
    , m_settings(std::move(settings))
    , m_values(std::move(values))
    , m_preset(preset)
{}

void PluginOptionsGroup::on_change_OG(const t_config_option_key& opt_id, const boost::any& value)
{
    change_opt_value(opt_id, value);
    commit(opt_id);
}

void PluginOptionsGroup::back_to_initial_value(const std::string& opt_key) { restore(m_get_initial_config(), opt_key); }

void PluginOptionsGroup::back_to_sys_value(const std::string& opt_key)
{
    if (have_sys_config())
        restore(m_get_sys_config(), opt_key);
}

void PluginOptionsGroup::reload_config()
{
    *m_values = m_settings->resolve(*m_preset);
    ConfigOptionsGroup::reload_config();
}

void PluginOptionsGroup::restore(const DynamicPrintConfig& preset, const std::string& opt_key)
{
    m_values->set_key_value(opt_key, m_settings->resolve(preset).option(opt_key)->clone());
    set_value(opt_key, get_config_value(*m_values, opt_key));
    commit(opt_key);
}

void PluginOptionsGroup::commit(const std::string& opt_key)
{
    // The change handler gets the preset's own options, so everything that follows an edit (the dirty
    // state, the plugins manifest, invalidating the slice) works as for any other setting.
    for (const std::string& key : m_settings->store(*m_preset, m_get_initial_config(), *m_values, opt_key))
        OptionsGroup::on_change_OG(key, boost::any());
}

Line live_reslice_line()
{
    Line line{wxEmptyString, wxEmptyString};
    line.full_width = 1;
    line.widget     = [](wxWindow* parent) {
        auto checkbox = new ::CheckBox(parent);
        checkbox->SetValue(wxGetApp().app_config->get_bool("auto_slice_after_change"));
        auto label = new Label(parent, Label::Body_14, _L("Re-slice after every change while the preview is open"));
        const wxString tooltip = _L("Every settings page shares this switch. It is \"Auto slice after changes\" in the Preferences, "
                                    "where you can also set how long to wait after a change.");
        checkbox->SetToolTip(tooltip);
        label->SetToolTip(tooltip);
        checkbox->Bind(wxEVT_TOGGLEBUTTON, [checkbox](wxCommandEvent& event) {
            wxGetApp().app_config->set_bool("auto_slice_after_change", checkbox->GetValue());
            wxGetApp().app_config->save();
            wxGetApp().plater()->schedule_auto_reslice();
            event.Skip();
        });

        auto sizer = new wxBoxSizer(wxHORIZONTAL);
        sizer->Add(checkbox, 0, wxALIGN_CENTER_VERTICAL);
        sizer->Add(label, 0, wxALIGN_CENTER_VERTICAL | wxLEFT, wxGetApp().em_unit());
        return sizer;
    };
    return line;
}

std::pair<wxString, wxString> plugin_settings_changes(const DynamicPrintConfig& lhs, const DynamicPrintConfig& rhs)
{
    std::pair<wxString, wxString> lines;
    for (const PluginSettingsPtr& settings : loaded_plugin_settings()) {
        const PluginSettingsConfig lhs_values = settings->resolve(lhs);
        const PluginSettingsConfig rhs_values = settings->resolve(rhs);
        for (const std::string& id : settings->diff(lhs, rhs)) {
            const wxString label = _(from_u8(settings->def().get(id)->label)) + ": ";
            for (auto [text, values] : {std::pair{&lines.first, &lhs_values}, std::pair{&lines.second, &rhs_values}})
                *text += (text->empty() ? "" : "\n") + label + get_string_value(id, *values);
        }
    }
    if (lines.first.empty()) {
        const std::string key = Preset::plugin_overrides_key(Preset::TYPE_PRINT);
        return {get_string_value(key, lhs), get_string_value(key, rhs)};
    }
    return lines;
}

} // namespace GUI
} // namespace Slic3r
