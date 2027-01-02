#pragma once
// Edit > Settings: editor preferences (UI scale, camera & input, tools & grid).

namespace oe::editor {
struct Preferences;
}

namespace oe::editor_app {

class AssetBrowser;
struct ToolSettings;

class SettingsDialog {
  public:
    void open(float ui_scale);
    void draw(editor::Preferences& preferences, ToolSettings& tools, AssetBrowser& browser);

  private:
    bool open_ = false;
    bool open_popup_ = false;
    float pending_ui_scale_ = 1.0f;
};

} // namespace oe::editor_app
