/* main.c - tk_primitives on the board: the portable suite (T-HIL-11). */
#include "board.h"

int primitives_main(void);

int main(void)
{
    board_init();
    return primitives_main();
}
