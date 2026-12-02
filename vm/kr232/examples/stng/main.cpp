#include "game.h"
#include "kr232_display.h"
#include "kr232_input.h"
#include "random.h"

#include <stdio.h>

int main(void) {
    Kr232Display display;
    Kr232Input input;
    Random random;

    Game game(&display, &input, &random);
    game.run();
    return 0;
}
