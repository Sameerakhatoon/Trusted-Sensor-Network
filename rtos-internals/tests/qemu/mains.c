/* mains.c - entry points that run a shared suite on this board. */
#include "board.h"

int primitives_main(void);
int inversion_main(void);

int main(void)
{
    board_init();
#if defined(RUN_PRIMITIVES)
    return primitives_main();
#elif defined(RUN_INVERSION)
    return inversion_main();
#else
#error "define RUN_PRIMITIVES or RUN_INVERSION"
#endif
}
