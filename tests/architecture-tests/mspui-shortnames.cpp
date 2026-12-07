// mspUI (Max) must drop the shortnames of the previous root groups when a new root group
// changes them : a stale shortname keeps reaching its old control, where the name has become
// ambiguous.
#include <cstdarg>
#include <cstdio>

// The Max API that mspUI.h calls, outside Max
static void post(const char* fmt, ...)
{
    va_list args;
    va_start(args, fmt);
    std::vprintf(fmt, args);
    va_end(args);
    std::printf("\n");
}
static void outlet_int(void*, long) {}

#include "faust/gui/meta.h"
#include "faust/midi/midi.h"
#include "faust/gui/MapUI.h"
#include "faust/gui/mspUI.h"

static int gCases    = 0;
static int gFailures = 0;

static void check(bool cond, const char* what)
{
    ++gCases;
    if (!cond) {
        ++gFailures;
        std::printf("FAIL %s\n", what);
    }
}

// A root group with the groups A and, optionally, B, each with a slider x and a bargraph y
static void addRoot(mspUI& ui, const char* root, FAUSTFLOAT* zones, bool withB)
{
    ui.openVerticalBox(root);
    ui.openHorizontalBox("A");
    ui.addHorizontalSlider("x", &zones[0], 0, 0, 1, 0.125);
    ui.addHorizontalBargraph("y", &zones[1], 0, 1);
    ui.closeBox();
    if (withB) {
        ui.openHorizontalBox("B");
        ui.addHorizontalSlider("x", &zones[2], 0, 0, 1, 0.125);
        ui.addHorizontalBargraph("y", &zones[3], 0, 1);
        ui.closeBox();
    }
    ui.closeBox();
}

int main()
{
    FAUSTFLOAT first[4]  = {};
    FAUSTFLOAT second[2] = {};
    mspUI      ui;

    addRoot(ui, "First", first, true);
    check(ui.isInputValue("A_x") && ui.isOutputValue("A_y"), "first root : A_x and A_y");

    addRoot(ui, "Second", second, false);
    check(!ui.isInputValue("A_x"), "stale input shortname A_x remains");
    check(!ui.isOutputValue("A_y"), "stale output shortname A_y remains");
    check(!ui.setValue("A_x", FAUSTFLOAT(0.5)), "stale shortname A_x still sets a control");
    check(first[0] == 0, "stale shortname A_x reaches /First/A/x");

    check(ui.setValue("First_A_x", FAUSTFLOAT(0.25)) && first[0] == FAUSTFLOAT(0.25), "First_A_x");
    check(ui.setValue("Second_A_x", FAUSTFLOAT(0.75)) && second[0] == FAUSTFLOAT(0.75), "Second_A_x");
    check(ui.setValue("B_x", FAUSTFLOAT(0.125)) && first[2] == FAUSTFLOAT(0.125), "B_x, still unique");
    check(ui.isOutputValue("First_A_y") && ui.isOutputValue("Second_A_y") && ui.isOutputValue("B_y"),
          "output shortnames");

    std::printf("%d cases, %d failures\n", gCases, gFailures);
    return gFailures ? 1 : 0;
}
