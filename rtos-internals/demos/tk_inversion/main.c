/* main.c - tk_inversion on the board: produces the T-LA-04 capture. */
#include "board.h"

int inversion_main(void);

int main(void)
{
    board_init();
    return inversion_main();
}
