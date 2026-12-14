#include "mass_spin_policy.h"
#include <cassert>
#include <cstring>

int main() {
    using namespace pgr_mass_spin;
    Config c;
    const char *run = "MS1|9|2|750|900|12";
    assert(parse(run, std::strlen(run), c));
    assert(c.token == 9 && c.mode == RUN && c.radius_m == 750 &&
           c.delay_ms == 900 && c.max_spins == 12);
    const char *preview = "MS1|10|1|25|250|0";
    assert(parse(preview, std::strlen(preview), c) && c.mode == PREVIEW && c.max_spins == 0);
    const char *invalid[] = {
        "MS1|0|2|500|1500|0", "MS1|1|3|500|1500|0", "MS1|1|9|500|1500|0",
        "MS1|1|2|24|1500|0", "MS1|1|2|5001|1500|0",
        "MS1|1|2|500|249|0", "MS1|1|2|500|10001|0",
        "MS1|1|2|500|1500|501", "MS1|1|2|500|1500|0|"
    };
    for (const char *s : invalid) assert(!parse(s, std::strlen(s), c));
    assert(!parse(nullptr, 0, c));
    return 0;
}
