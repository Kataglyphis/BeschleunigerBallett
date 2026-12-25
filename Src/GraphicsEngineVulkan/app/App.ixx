module;

#include <optional>
#include <string>

#include "common/SavedViews.hpp"

export module kataglyphis.vulkan.app;

export namespace Kataglyphis {
/// What the command line hands the start.
struct AppOptions
{
    /// The model to start with, absolute or below Resources/; empty for KATAGLYPHIS_MODEL_OVERRIDE or the default.
    std::string startupModel;
    /// The status bar's line for what the startup chain could not use, startupNotice's; empty for none.
    std::string startupNotice;
    /// The view to show once the startup model is in; without one the scene's start view.
    std::optional<SavedView> startupView;
};

/// How a run ended.
struct AppOutcome
{
    int exitCode = 0;
    /// The Renderer tab's Use: the relaunch name of the adapter to start again on; empty for none.
    std::string restartAdapter{};
};

class App
{
  public:
    App();

    static AppOutcome run(const AppOptions &options = {});

    ~App();
};
}// namespace Kataglyphis
