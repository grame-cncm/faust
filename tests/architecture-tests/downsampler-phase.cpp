#include <algorithm>
#include <iostream>
#include <memory>
#include <vector>

#include "faust/dsp/dsp-adapter.h"

static std::vector<FAUSTFLOAT> render(dsp& processor, std::vector<FAUSTFLOAT>& input, int block)
{
    std::vector<FAUSTFLOAT> output(input.size());
    for (int offset = 0; offset < int(input.size()); offset += block) {
        FAUSTFLOAT* inputs[]  = {input.data() + offset};
        FAUSTFLOAT* outputs[] = {output.data() + offset};
        processor.compute(0, inputs, outputs);
        processor.compute((std::min)(block, int(input.size()) - offset), inputs, outputs);
    }
    return output;
}

int main()
{
    int  cases = 0, failures = 0;
    long samples = 0;
    // A multiple of every supported factor, longer than the adapter's internal slice.
    std::vector<FAUSTFLOAT> input(12384);
    for (int i = 0; i < int(input.size()); ++i) {
        input[i] = FAUSTFLOAT((i % 29) - 14) / 16;
    }
    for (int factor : {2, 3, 4, 8, 16, 32}) {
        for (int filter = 0; filter <= 4; ++filter) {
            std::string          error;
            std::unique_ptr<dsp> reference(
                createSRAdapter<FAUSTFLOAT>(new dsp_bus(1), error, factor, 0, filter));
            reference->init(48000);
            auto expected = render(*reference, input, 96);
            // With the identity filter the decimation/insertion oracle is exact.
            if (filter == 0) {
                for (int i = 0; i < int(input.size()); ++i) {
                    expected[i] = (i % factor == 0) ? input[i] : FAUSTFLOAT(0);
                }
            }
            for (int block : {1, 2, 3, 64, 127, 4097}) {
                for (int reset = 0; reset < 4; ++reset) {
                    std::unique_ptr<dsp> processor(
                        createSRAdapter<FAUSTFLOAT>(new dsp_bus(1), error, factor, 0, filter));
                    processor->init(48000);
                    if (reset != 0) {
                        FAUSTFLOAT  in = 1, out = 0;
                        FAUSTFLOAT* inputs[]  = {&in};
                        FAUSTFLOAT* outputs[] = {&out};
                        processor->compute(1, inputs, outputs);
                        if (reset == 1) {
                            processor->instanceClear();
                        }
                        if (reset == 2) {
                            processor->instanceInit(48000);
                        }
                        if (reset == 3) {
                            processor->init(48000);
                        }
                    }
                    auto actual = render(*processor, input, block);
                    int  first  = -1;
                    for (int i = 0; i < int(input.size()); ++i) {
                        ++samples;
                        if (actual[i] != expected[i] && first < 0) {
                            first = i;
                        }
                    }
                    ++cases;
                    if (first >= 0) {
                        ++failures;
                        std::cerr << "FAIL factor=" << factor << " filter=" << filter
                                  << " block=" << block << " reset=" << reset << " sample=" << first
                                  << " expected=" << expected[first] << " actual=" << actual[first]
                                  << '\n';
                    }
                }
            }
        }
    }
    std::cout << cases << " cases, " << samples << " samples, " << failures << " failures\n";
    return failures ? 1 : 0;
}
