/* check.h - the smallest test helper */
#include <stdio.h>
#include <stdlib.h>
static int fails, checks;
#define CHECK(c) do { checks++; if (!(c)) { fails++; fprintf(stderr, "%s:%d: CHECK(%s) failed\n", __FILE__, __LINE__, #c); } } while (0)
#define DONE() do { printf("%s: %d checks, %d failed\n", __FILE__, checks, fails); return fails ? 1 : 0; } while (0)
