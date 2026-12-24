#include <krc/krwin>

const window_theme krwin_default_theme = {
    {{DISPLAY_COLOR_WHITE, DISPLAY_COLOR_BLUE},
     {DISPLAY_COLOR_WHITE, DISPLAY_COLOR_BLUE},
     {DISPLAY_COLOR_WHITE, DISPLAY_COLOR_BLACK}},
    {{DISPLAY_COLOR_GREY, DISPLAY_COLOR_BLACK},
     {DISPLAY_COLOR_GREY, DISPLAY_COLOR_BLACK},
     {DISPLAY_COLOR_GREY, DISPLAY_COLOR_BLACK}}};

krwin::krwin(const display_viewport &panel)
    : krwin(panel, nullptr, false, krwin_default_theme) {}

krwin::krwin(const display_viewport &panel, const char *title)
    : krwin(panel, title, false, krwin_default_theme) {}

krwin::krwin(const display_viewport &panel, const char *title, bool border)
    : krwin(panel, title, border, krwin_default_theme) {}

krwin::krwin(const display_viewport &panel, const char *title, bool border,
             const window_theme &theme)
    : panel_(panel), viewport_(panel), theme_(theme), title_(title ? title : ""),
      border_(border), active_(false)
{
    // If there is a title, it will subtract 1 row from the viewport height to make space for the title.
    if (!title_.empty())
    {
        viewport_.rows = panel_.rows - 1;
        viewport_.row = panel_.row + 1;
    }
    // If there is a border, it will subtract 2 rows and 2 columns from the viewport to make space for the border.
    if (border_)
    {
        viewport_.rows = panel_.rows - 2;
        viewport_.cols = panel_.cols - 2;
        viewport_.col = panel_.col + 1;
    }
    Paint(true);
}

int krwin::Paint(bool clearVp)
{
    // Implementation of the Paint function goes here.
    // This function should handle drawing the window panel based on the current theme and state.
    // If 'clear' is true, it should clear the panel before drawing.
    struct display_cursor_info saved_cursor_info;
    display_get_cursor(&saved_cursor_info);
    uint32_t saved_fg;
    uint32_t saved_bg;
    display_get_color(&saved_fg, &saved_bg);

    if (clearVp)
    {
        struct display_viewport saved_viewport_info;
        display_get_viewport(&saved_viewport_info);
        display_set_viewport(panel_.row, panel_.col, panel_.rows, panel_.cols);
        display_clear();
        display_set_viewport(saved_viewport_info.row, saved_viewport_info.col, saved_viewport_info.rows, saved_viewport_info.cols);
    }
    if (!title_.empty())
    {
        struct display_cursor_info temp_cursor_info;
        temp_cursor_info.row = panel_.row;
        temp_cursor_info.col = panel_.col;
        temp_cursor_info.visible = false;
        // Draw the title row here.
        display_set_color(current_style().title.foreground, current_style().title.background);
        display_cursor(&temp_cursor_info); // Move cursor to the start of the title row
        display_clear_cells(panel_.cols);
        display_puts(title_.c_str());          // Draw the title text
        display_set_color(saved_fg, saved_bg); // Restore the previous color after drawing the title
        display_cursor(&saved_cursor_info);    // Restore the cursor position after drawing the title
    }
    if (border_)
    {
        display_viewport border_top = {static_cast<uint16_t>(panel_.row + (title_.empty() ? 0 : 1)), panel_.col, 1, panel_.cols};
        display_viewport border_bottom = {static_cast<uint16_t>(panel_.row + panel_.rows - 1), panel_.col, 1, panel_.cols};
        display_viewport border_left = {static_cast<uint16_t>(panel_.row + (title_.empty() ? 0 : 1)), panel_.col, static_cast<uint16_t>(panel_.rows - 1), 1};
        display_viewport border_right = {panel_.row, static_cast<uint16_t>(panel_.col + panel_.cols - 1), static_cast<uint16_t>(panel_.rows - 1), 1};

        display_change_color_bg(&border_top, current_style().border.background);
        display_change_color_bg(&border_bottom, current_style().border.background);
        display_change_color_bg(&border_left, current_style().border.background);
        display_change_color_bg(&border_right, current_style().border.background);
        display_change_color_fg(&border_top, current_style().border.foreground);
        display_change_color_fg(&border_bottom, current_style().border.foreground);
        display_change_color_fg(&border_left, current_style().border.foreground);
        display_change_color_fg(&border_right, current_style().border.foreground);
    }

    display_cursor(&saved_cursor_info);

    return 0;
}
