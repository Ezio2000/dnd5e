// ... and within C++11.
#include "dnd5e/dnd5e.h"

#include <type_traits>

static_assert(std::is_standard_layout<dnd_command>::value && std::is_standard_layout<dnd_event>::value, "plain data");

int main()
{
    dnd_command c = dnd_command();
    c.type = DND_CMD_END_TURN;
    dnd_event e;
    return dnd_submit(nullptr, &c) == DND_E_ARG && !dnd_next_event(nullptr, &e) ? 0 : 1;
}
