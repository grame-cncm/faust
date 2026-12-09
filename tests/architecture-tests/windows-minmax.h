// The min and max macros that <windows.h> defines unless NOMINMAX is defined (the Max SDK, among
// others, includes it so). Forced before an architecture header with -include, after the standard
// headers as in a Windows host : the header must write (std::min)(a, b) and
// (std::numeric_limits<T>::max)(), which the macros do not touch.
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iomanip>
#include <iterator>
#include <limits>
#include <locale>
#include <map>
#include <set>
#include <sstream>
#include <string>
#include <vector>

#ifndef max
#define max(a, b) (((a) > (b)) ? (a) : (b))
#endif
#ifndef min
#define min(a, b) (((a) < (b)) ? (a) : (b))
#endif
