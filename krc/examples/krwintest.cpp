
#include <stdio.h>
#include <krc/krwin>
#include <stdlib.h>

const display_viewport panelUpperStatus = {1, 1, 1, 40};
const display_viewport panelUpperLeft = {5, 5, 10, 35};
const display_viewport panelUpperRight = {5, 40, 10, 35};
const display_viewport panelLowerLeft = {25, 5, 5, 35};
const display_viewport panelLowerRight = {25, 40, 5, 35};
krwin UpperLeft(panelUpperLeft, "Header Left", true);
krwin UpperRight(panelUpperRight, "Header Right", false);
krwin LowerLeft(panelLowerLeft, nullptr, true);
krwin LowerRight(panelLowerRight, nullptr, false);
krwin UpperStatus(panelUpperStatus, nullptr, false);

void UpdateLeft()
{
    UpperLeft.Activate();
    
    for (int i = 1; i <= 7; i++)
    {
        printf("Updating Left Panel Line %d\n", i);
        // sleep(100);
    }
    UpperLeft.Deactivate();
}
void UpdateLowerLeft()
{
    LowerLeft.Activate();
    
    for (int i = 1; i <= 7; i++)
    {
        printf("Lower Left Panel Line %d\n", i);
        // sleep(100);
    }
    LowerLeft.Deactivate();
}
void UpdateRight()
{
    UpperRight.Activate();
    
    for (int i = 1; i <= 11; i++)
    {
        printf("Updating Right Panel Line %d\n", i);
        //sleep(100);
    }
    UpperRight.Deactivate();
}

void UpdateLowerRight()
{
    LowerRight.Activate();
    
    for (int i = 1; i <= 7; i++)
    {
        printf("Lower Right Panel Line %d\n", i);
        // sleep(100);
    }
    LowerRight.Deactivate();
}
int main(void)
{
    display_grid grid;
    if (display_set_grid(40, 80, false) != DISPLAY_OK)
    {
        return 6;
    }
    display_set_color(DISPLAY_COLOR_WHITE, DISPLAY_COLOR_BLACK);
    display_clear();

    while (1)
    {
        UpperStatus.Activate();
        display_cursor_info theCursor;
        display_get_cursor(&theCursor);
        theCursor.visible=false;
        display_cursor(&theCursor); 
        display_get_grid(&grid);
        display_clear();
        printf("Grid: rows=%d, cols=%d", grid.rows, grid.cols);
        UpperStatus.Deactivate();

        UpdateLeft();
        UpdateLowerLeft();
        UpdateRight();
        UpdateLowerRight(); 
    }

    return 0;
}
