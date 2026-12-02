/* fact.c - Computes 8! to verify the simulated CPU's result. Owner: Mokshit */
#include <stdio.h>

/* Computes 8! by multiplying the numbers from 2 through 8. */
unsigned short factorial(void) {
    unsigned short n = 8, result = 1, i;
    for (i = 2; i <= n; i++)
        result = result * i;
    return result;
}

/* Prints the result so it can be compared with the simulated CPU's answer. */
int main(void)
{
    printf("%u\n", (unsigned)factorial());
    return 0;
}
