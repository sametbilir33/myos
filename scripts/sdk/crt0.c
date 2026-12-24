#include "myos_sdk.h"

extern int main(void);

void _start(void)
{
    int ret = main();
    sys_exit(ret);
}
