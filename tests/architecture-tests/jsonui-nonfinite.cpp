// JSONUI must write valid JSON when a widget value is infinite (in single precision, a bound
// beyond the range of float) : JSON has no literal for the infinities, and the parser of the
// architectures stops on "inf". The value is written as the largest finite value of its sign.
#include <cmath>
#include <cstdio>
#include <limits>
#include <map>
#include <string>
#include <vector>

#include "faust/gui/JSONUI.h"
#include "faust/gui/SimpleParser.h"

static int gCases    = 0;
static int gFailures = 0;

static void check(bool cond, const std::string& what)
{
    ++gCases;
    if (!cond) {
        ++gFailures;
        std::printf("FAIL %s\n", what.c_str());
    }
}

template <typename REAL>
static void test(const char* type, bool extended)
{
    const REAL inf = std::numeric_limits<REAL>::infinity();
    const REAL max = (std::numeric_limits<REAL>::max)();
    std::string what = std::string(type) + (extended ? " extended" : "") + " : ";

    JSONUIReal<REAL> ui;
    ui.init("nonfinite", "nonfinite.dsp", 0, 1, -1, "", "", "", "", std::vector<std::string>(),
            std::vector<std::string>(), -1, PathTableType(), MemoryLayoutType(), InstComplexity(),
            extended);
    REAL slider = 0, bargraph = 0;
    ui.openVerticalBox("nonfinite");
    ui.addHorizontalSlider("x", &slider, REAL(0.25), -inf, inf, REAL(0.125));
    ui.addHorizontalBargraph("y", &bargraph, -inf, REAL(1));
    ui.closeBox();
    std::string json = ui.JSON();

    check(json.find("inf") == std::string::npos, what + "no inf in " + json);

    const char* p = json.c_str();
    std::map<std::string, std::pair<std::string, double> > meta0;
    std::map<std::string, std::string>                     meta1;
    std::map<std::string, std::vector<std::string> >       meta2;
    std::vector<itemInfo>                                  items;
    check(parseJson(p, meta0, meta1, meta2, items), what + "the JSON parses");
    const itemInfo* px = nullptr;
    const itemInfo* py = nullptr;
    for (const itemInfo& it : items) {
        if (it.type == "hslider") px = &it;
        if (it.type == "hbargraph") py = &it;
    }
    check(px && py, what + "the slider and the bargraph are read back");
    if (!px || !py) return;

    // Read back in the type of the DSP, the bounds are the extreme finite values
    const itemInfo& x = *px;
    const itemInfo& y = *py;
    check(std::isfinite(REAL(x.fmin)) && std::isfinite(REAL(x.fmax)) && REAL(x.fmin) < -max / 2
              && REAL(x.fmax) > max / 2,
          what + "slider bounds read back as finite extreme values");
    // The extended JSON writes the digits that read back as the same value
    if (extended) {
        check(REAL(x.fmin) == -max && REAL(x.fmax) == max, what + "slider bounds exactly -max, max");
    }
    check(REAL(x.init) == REAL(0.25) && REAL(x.step) == REAL(0.125), what + "finite values unchanged");
    check(std::isfinite(REAL(y.fmin)) && REAL(y.fmin) < -max / 2 && REAL(y.fmax) == REAL(1),
          what + "bargraph bounds");
}

int main()
{
    test<float>("float", false);
    test<float>("float", true);
    test<double>("double", false);
    test<double>("double", true);
    std::printf("%d cases, %d failures\n", gCases, gFailures);
    return gFailures ? 1 : 0;
}
