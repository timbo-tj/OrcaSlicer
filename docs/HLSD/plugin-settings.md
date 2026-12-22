# Plugin settings pages: High Level Design

## Purpose and scope

A slicing-pipeline capability can declare its settings, and Orca shows them on a page of
their own among the process settings. The rows are ordinary settings rows: they have
tooltips, units, levels (Simple, Advanced, Expert) and undo arrows, they are found by the
settings search, and their changes are listed when a modified preset is left.

The settings apply to the whole print. Objects and plates have no plugin settings page.

## Declaring settings

`get_settings()` returns the declaration. Orca calls it once, when the plugin loads.

```python
class Fins(orca.slicing.SlicingPipelineCapabilityBase):
    def get_name(self):
        return "Support Fins"

    def get_settings(self):
        return {
            "page": "Support Fins",
            "switch": "enabled",
            "groups": [{"title": "Fins", "settings": [
                {"key": "enabled", "label": "Add fins", "type": "bool", "default": True},
                {"key": "shape", "label": "Shape", "type": "select", "default": "flat",
                 "options": [["flat", "Flat"], ["ribbed", "Ribbed"]]},
                {"key": "ribs", "label": "Ribs", "type": "int", "default": 3, "min": 1, "max": 9,
                 "level": "advanced", "tooltip": "Ribs on each fin.",
                 "visible_when": {"shape": ["ribbed"]}},
            ]}],
        }

    def execute(self, ctx):
        config = json.loads(self.get_config())
```

- `type` is `bool`, `int`, `float`, `percent`, `string` or `select`. `default` is required
  and has to be of that type.
- `unit`, `min`, `max`, `tooltip` and `level` are optional. Every setting is Simple unless
  `level` says otherwise.
- `visible_when` shows a row only while each named setting has one of the listed values.
- `switch` names the bool setting that turns the capability on.

A malformed declaration costs the capability its page, not its ability to load. The reason
is in the log.

## Where the values live

The page adds no storage. A capability's config is its entry in the process preset's
`print_plugin_config_overrides`, over its global config, and `get_config()` returns it as
before. `PluginSettings` translates between that JSON and typed options. Keys the
declaration does not mention are kept.

`PluginSettingsConfig` is a `DynamicPrintConfig` with the declared options as its
definition, so the field, search and formatting code needs no plugin-specific branches.
Option ids are `plugin:<capability>:<key>`; they never appear in presets or G-code.

`PluginOptionsGroup` writes an edit through to the preset and reports the preset options
it changed. From there the edit takes the path of any other setting, including the plugins
manifest and slice invalidation.

## The switch

The switch reads as on when the preset selects the capability and its bool is true.
Turning it on does both. Turning it off only clears the bool, because Orca discards the
stored settings of a capability that is not selected. If the saved preset does not select
the capability and no other setting differs, turning it off removes the selection as well,
which leaves the preset unmodified. The other rows are disabled while the capability is off.

## Modified settings

The preset stores a capability's settings as one text. `PluginSettings::diff()` compares
two presets setting by setting for the page's markers. When an edit brings the settings
back to their saved values, the saved text is restored as it was, since equal settings can
be written in more than one way.

The dialogs for unsaved changes and for comparing presets have one row for all plugin
settings, as they are saved together. The row lists each setting that differs.

## Loading and unloading

The process tab rebuilds its plugin pages when a plugin or capability is loaded, unloaded,
enabled or disabled. Pages are matched by title, so a repeated title gets a number.
