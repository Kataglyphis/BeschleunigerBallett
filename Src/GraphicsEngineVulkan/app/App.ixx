module;

#include <functional>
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
    /// Starts the program again on the adapter with this relaunch name, for a renderer that fails past any way back.
    std::function<bool(const std::string &)> restart;
    /// The view to show once the startup model is in; without one the scene's start view.
    std::optional<SavedView> startupView;
    /// Start from the defaults the user saved; without, as shipped, and saving them still works.
    bool takeUserDefaults = true;
};

/// How a run ended.
struct AppOutcome
{
    int exitCode = 0;
    /// The adapter to start again on, by its relaunch name, after a move that left no renderer; empty for none.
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
