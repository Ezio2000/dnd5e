// The public header has to stay within C99.
#include "dnd5e/dnd5e.h"

int main(void)
{
    dnd_command c = {0};
    c.type = DND_CMD_END_TURN;
    return dnd_submit(NULL, &c) == DND_E_ARG && dnd_status_name(DND_OK) != NULL ? 0 : 1;
}
