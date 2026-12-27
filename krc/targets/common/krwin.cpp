#include <krc/krwin>

const window_theme krwin_default_theme = {
    {{DISPLAY_COLOR_WHITE, DISPLAY_COLOR_BLUE},
     {DISPLAY_COLOR_WHITE, DISPLAY_COLOR_GREY},
     {DISPLAY_COLOR_WHITE, DISPLAY_COLOR_BLACK}},
    {{DISPLAY_COLOR_WHITE, DISPLAY_COLOR_GREY},
     {DISPLAY_COLOR_WHITE, DISPLAY_COLOR_GREY},
     {DISPLAY_COLOR_WHITE, DISPLAY_COLOR_BLACK}}};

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
        if (viewport_.rows > 0)
        {
            viewport_.rows = viewport_.rows - 1;
            viewport_.row = viewport_.row + 1;
        }
    }
    // If there is a border, it will subtract 2 rows and 2 columns from the viewport to make space for the border.
    if (border_)
    {
        if (viewport_.rows >= 2)
        {
            viewport_.rows = viewport_.rows - 2;
            viewport_.row = viewport_.row + 1;
        }
        else
        {
            viewport_.rows = 0;
        }
        if (viewport_.cols >= 2)
        {
            viewport_.cols = viewport_.cols - 2;
            viewport_.col = viewport_.col + 1;
        }
        else
        {
            viewport_.cols = 0;
        }
    }
    cursor_color_ = current_style().body;  // Initialize the cursor color to the body color of the current style
    cursor_ = {0,0,1}; // This cursor will be relative to the viewport's top-left corner
    Paint();
}

int krwin::Paint()
{
    // Implementation of the Paint function goes here.
    // The paint is for the window panel, including the title, border
    // There should not be a viewport in effect when drawing the title and border; we use absolute positions instead.
    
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
    }
    if (border_)
    {
        display_viewport border_top = {static_cast<uint16_t>(panel_.row + (title_.empty() ? 0 : 1)), panel_.col, 1, panel_.cols};
        display_viewport border_bottom = {static_cast<uint16_t>(panel_.row + panel_.rows - 1), panel_.col, 1, panel_.cols};
        display_viewport border_left = {static_cast<uint16_t>(panel_.row + (title_.empty() ? 0 : 1)), panel_.col, static_cast<uint16_t>(panel_.rows - 1), 1};
        display_viewport border_right = {panel_.row +(title_.empty() ? 0 : 1), static_cast<uint16_t>(panel_.col + panel_.cols - 1), static_cast<uint16_t>(panel_.rows - 1), 1};

        display_change_color_bg(&border_top, current_style().border.background);
        display_change_color_bg(&border_bottom, current_style().border.background);
        display_change_color_bg(&border_left, current_style().border.background);
        display_change_color_bg(&border_right, current_style().border.background);
        display_change_color_fg(&border_top, current_style().border.foreground);
        display_change_color_fg(&border_bottom, current_style().border.foreground);
        display_change_color_fg(&border_left, current_style().border.foreground);
        display_change_color_fg(&border_right, current_style().border.foreground);
    }
    
    return 0;
}
