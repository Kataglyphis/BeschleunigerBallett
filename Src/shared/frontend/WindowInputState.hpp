#ifndef KATAGLYPHIS_SHARED_FRONTEND_WINDOW_INPUT_STATE_HPP
#define KATAGLYPHIS_SHARED_FRONTEND_WINDOW_INPUT_STATE_HPP

#include <array>
#include <cstddef>

namespace Kataglyphis::Frontend {
inline constexpr std::size_t window_key_count = 1024;

/// A left drag that began over the scene, in cursor units, screen-down positive as Rust's orbit takes them.
struct OrbitDragState
{
    bool active{ false };
    /// The first move after the press only sets `last_x`/`last_y`, as Rust's controller forgets its cursor on a press.
    bool seeded{ false };
    float last_x{};
    float last_y{};
    float x_change{};
    float y_change{};
};

struct WindowInputState
{
    std::array<bool, window_key_count> keys{};
    float last_x{};
    float last_y{};
    float x_change{};
    float y_change{};
    bool mouse_first_moved{ true };
    bool look_mode_active{ false };
    OrbitDragState orbit;
    /// Wheel notches over the scene since the frame last consumed them, positive away from the user.
    float scroll_change{};
};
}// namespace Kataglyphis::Frontend

#endif