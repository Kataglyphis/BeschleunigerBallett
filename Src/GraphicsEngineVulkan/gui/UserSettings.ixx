module;

#include <filesystem>
#include <memory>
#include <string>

export module kataglyphis.vulkan.user_settings;

import kataglyphis.vulkan.render_settings;

// OxidANT's settings schema, the file and the undo over it, whose bridge header only this module's .cpp includes.
export namespace Kataglyphis {

/// The editor's docks at a UI scale of 1, which the user's defaults keep beside the settings.
struct EditorLayout
{
    float sceneWidth = 0.0F;
    float inspectorWidth = 0.0F;
    float profilerHeight = 0.0F;
    bool showScene = true;
    bool showInspector = true;
    bool showProfiler = true;
    float uiScale = 1.0F;

    bool operator==(const EditorLayout &) const = default;
};

/// The docks' smallest sizes, OxidANT's; the window decides how much more they get.
inline constexpr float kMinSceneDockWidth = 180.0F;
inline constexpr float kMinInspectorDockWidth = 260.0F;
inline constexpr float kMinProfilerDockHeight = 116.0F;

/// The layout both editors start with and go back to.
[[nodiscard]] EditorLayout defaultEditorLayout();

/// What the View menu asks to do with the user's own defaults.
enum class PreferencesRequest : unsigned char { None, Save, Forget };

/// What became of such a request, for the status bar.
struct PreferencesAnswer
{
    bool done = false;
    std::string text;
};

/// This user's folder for the settings of both renderers; empty where the environment names none.
[[nodiscard]] std::filesystem::path userSettingsFolder();

/// The user's own defaults, the one file the Rust viewer reads and writes too. Nothing is saved before the user asks.
class UserPreferences
{
  public:
    /// An empty folder keeps nothing.
    explicit UserPreferences(const std::filesystem::path &folder);
    UserPreferences(const UserPreferences &) = delete;
    UserPreferences &operator=(const UserPreferences &) = delete;
    UserPreferences(UserPreferences &&) noexcept;
    UserPreferences &operator=(UserPreferences &&) noexcept;
    ~UserPreferences();

    /// Reads the file, and with `takeUp` puts what it holds on screen. Returns why it does not read, else nothing.
    std::string open(bool takeUp, RenderSettings &settings, EditorLayout &layout);
    /// Whether the file asks for levels of detail, which a scene's load builds; false without a readable one.
    [[nodiscard]] bool wantLevelsOfDetail() const;
    PreferencesAnswer save(const RenderSettings &settings, const EditorLayout &layout);
    /// What is on screen stays; the next start is the program's own.
    PreferencesAnswer forget();

  private:
    struct Impl;
    std::unique_ptr<Impl> impl;
};

/// The editor's steps back and forth, a scene's and a moment's settings among them.
class SettingsHistory
{
  public:
    SettingsHistory();
    SettingsHistory(const SettingsHistory &) = delete;
    SettingsHistory &operator=(const SettingsHistory &) = delete;
    SettingsHistory(SettingsHistory &&) noexcept;
    SettingsHistory &operator=(SettingsHistory &&) noexcept;
    ~SettingsHistory();

    /// Takes note of what the last frame left; while `held`, a drag or a text field goes on and its step waits.
    void observe(const RenderSettings &now, bool held);
    /// Puts the state a step back on screen, if there is one.
    void undo(RenderSettings &settings);
    /// Puts back what undo() took, until something else changes.
    void redo(RenderSettings &settings);
    [[nodiscard]] bool canUndo() const;
    [[nodiscard]] bool canRedo() const;
    /// Another scene is on screen, whose settings start the steps over.
    void forget();

  private:
    struct Impl;
    std::unique_ptr<Impl> impl;
};

}// namespace Kataglyphis
