// an integer sum 3 (r + 1) stays integer when its number is distributed : the recursion wraps
// around as an int, and its remainder is that of an int
process = _ <: _, (((+(1) : *(3)) ~ _) % 1000 : float : /(1000.0)) : +;
