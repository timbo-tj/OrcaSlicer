#pragma once

#include <memory>
#include <string>
#include <utility>

#include "OptionsGroup.hpp"
#include "slic3r/plugin/PluginSettings.hpp"

namespace Slic3r {
namespace GUI {

class Page;

// One capability's page in the process settings, with the values its fields show.
struct PluginSettingsPage
{
    PluginSettingsPtr                     settings;
    std::shared_ptr<PluginSettingsConfig> values;
    std::shared_ptr<Page>                 page;
};

// Option group over plugin settings. Its fields edit a copy of the values, and every change is written
// through to the process preset, which stays the only place they are stored.
class PluginOptionsGroup : public ConfigOptionsGroup
{
public:
    PluginOptionsGroup(wxWindow* parent, const wxString& title, const wxString& icon, PluginSettingsPtr settings,
                       std::shared_ptr<PluginSettingsConfig> values, DynamicPrintConfig* preset);

    void on_change_OG(const t_config_option_key& opt_id, const boost::any& value) override;
    void back_to_initial_value(const std::string& opt_key) override;
    void back_to_sys_value(const std::string& opt_key) override;
    void reload_config() override;

private:
    void restore(const DynamicPrintConfig& preset, const std::string& opt_key);
    void commit(const std::string& opt_key);

    PluginSettingsPtr                     m_settings;
    std::shared_ptr<PluginSettingsConfig> m_values;
    DynamicPrintConfig*                   m_preset;
};

// A row with a switch for re-slicing on every change. It is the application's "Auto slice after changes"
// preference, put next to the settings it helps to try out.
Line live_reslice_line();

// The plugin settings that differ between two process presets, as "label: value" lines for each side.
// When the stored configs differ in something no loaded plugin declares, the stored text itself.
std::pair<wxString, wxString> plugin_settings_changes(const DynamicPrintConfig& lhs, const DynamicPrintConfig& rhs);

} // namespace GUI
} // namespace Slic3r
