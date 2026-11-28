#define _DEFAULT_SOURCE

#include <stdlib.h>
#include "dispatcher.h"

int main(void) {
    return dispatcher_run() == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}