/*
    The multi controls of mspUI (Max): each sample of the multi signal sets the control declared
    [multi:n], n being the place of the sample in the signal modulo 256. max-msp64.cpp gives it
    the samples of Max, which are double whatever FAUSTFLOAT is: read as FAUSTFLOAT float, the
    controls got the halves of the double samples.
*/
#include <cstdarg>
#include <cstdio>
#include <vector>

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

// The multi indexes of the controls, and a control that is not a multi control
static const int kIndexes[] = {0, 1, 2, 3, 100, 255};
static const int kControls  = sizeof(kIndexes) / sizeof(kIndexes[0]);

// The value of the sample at 'position' in the whole multi signal: exact in float
static double sample(long position)
{
    return double(position % 97) / 8. - 4.;
}

/*
    Gives the controls the multi signal in blocks of 'blocks' samples, as REAL samples, and
    checks every control after each block.
*/
template <typename REAL>
static void check(const char* type, const std::vector<int>& blocks)
{
    mspUI ui;
    FAUSTFLOAT zones[kControls + 1];
    // mspUI keeps the pointers to the names and the metadata, as the literals of the generated code
    char names[kControls + 1][16];
    char indexes[kControls][16];
    ui.openVerticalBox("multi");
    for (int i = 0; i <= kControls; i++) {
        zones[i] = FAUSTFLOAT(-100);
        snprintf(names[i], sizeof(names[i]), "c%d", i);
        if (i < kControls) {
            snprintf(indexes[i], sizeof(indexes[i]), "%d", kIndexes[i]);
            ui.declare(&zones[i], "multi", indexes[i]);
        }
        ui.addHorizontalSlider(names[i], &zones[i], 0, -100, 100, 0.125);
    }
    ui.closeBox();

    gCases++;
    if (!ui.isMulti()) {
        gFailures++;
        printf("FAIL %s: no multi control\n", type);
        return;
    }

    // The value each control must have, -100 before its first sample
    std::vector<double> expected(kControls + 1, -100.);
    long position = 0;
    for (int count : blocks) {
        std::vector<REAL> signal(count);
        for (int read = 0; read < count; read++) {
            signal[read] = REAL(sample(position + read));
            for (int i = 0; i < kControls; i++) {
                if ((position + read) % 256 == kIndexes[i]) expected[i] = sample(position + read);
            }
        }
        ui.setMultiValues(signal.data(), count);
        position += count;
        for (int i = 0; i <= kControls; i++) {
            gCases++;
            if (double(zones[i]) != expected[i]) {
                gFailures++;
                printf("FAIL %s samples, after %ld samples: control %s is %g instead of %g\n",
                       type, position, names[i], double(zones[i]), expected[i]);
            }
        }
    }
}

int main()
{
    // Blocks within the 256 indexes, across their end, longer than them, and empty
    const std::vector<int> blocks = {4, 64, 200, 1, 0, 513, 3};
    check<double>("double", blocks);
    check<float>("float", blocks);
    printf("%d cases, %d failures\n", gCases, gFailures);
    return gFailures ? 1 : 0;
}
