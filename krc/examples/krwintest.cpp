
#include <krc/krwin>

int main(void)
{
    display_grid grid;
    if (display_get_grid(&grid) != DISPLAY_OK || grid.rows < 10 || grid.cols < 40)
        return 1;

    const display_viewport panel = {2, 4, 8, 36};
    krwin window(panel, "krwin test", true);
    window.Activate();

    const window_style &style = window.current_style();
    const display_cursor_info cursor = {0, 0, 1};
    if (display_set_color(style.body.foreground, style.body.background) != DISPLAY_OK ||
        display_cursor(&cursor) != DISPLAY_OK ||
        display_puts("Hello from krwin!") != DISPLAY_OK)
        return 1;

    window.Deactivate();
    return 0;
}
