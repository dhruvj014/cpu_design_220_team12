/* fact_c.inc - Factorial function supplied as source text to the C-subset compiler.
   Excludes printing and main because the compiler accepts only the calculation. Owner: Mokshit */
"unsigned short factorial(void) {\n"
"    unsigned short n = 8, result = 1, i;\n"
"    for (i = 2; i <= n; i++)\n"
"        result = result * i;\n"
"    return result;\n"
"}\n"
