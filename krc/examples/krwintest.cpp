
#include <stdio.h>
#include <krc/krwin>

int main(void)
{
    display_grid grid;
    if (display_get_grid(&grid) != DISPLAY_OK || grid.rows < 10 || grid.cols < 40)
        return 1;

    const display_viewport panel = {10, 10, 16, 64};

    krwin window(panel, "Hello Stoolhead", false);
    window.Activate();

    // We now have an active window! Let us trying printing some stuff

    printf("Hello from krwin!\n");
    printf("This line is just for you! \n");

    window.Deactivate();
    return 0;
}
