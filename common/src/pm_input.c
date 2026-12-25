#include <string.h>
#include <pspctrl.h>
#include "pspmin.h"

/* analog nub dead zone: the centre value is about 128 */
#define STICK_LOW  72
#define STICK_HIGH 184

static unsigned int last_buttons;

void pm_input_init(void)
{
    sceCtrlSetSamplingCycle(0);
    sceCtrlSetSamplingMode(PSP_CTRL_MODE_ANALOG);
    last_buttons = 0;
}

unsigned int pm_input_peek(void)
{
    SceCtrlData pad;
    memset(&pad, 0, sizeof(pad));
    if (sceCtrlPeekBufferPositive(&pad, 1) <= 0)
        return 0;
    return pad.Buttons;
}

/* Reads the pad (blocks until the next sampling cycle, about one frame).
 * The analog nub also works as LEFT/RIGHT/UP/DOWN. */
void pm_input_poll(PmInput *in)
{
    memset(&in->pad, 0, sizeof(in->pad));
    sceCtrlReadBufferPositive(&in->pad, 1);
    if (in->pad.Lx < STICK_LOW)
        in->pad.Buttons |= PSP_CTRL_LEFT;
    else if (in->pad.Lx > STICK_HIGH)
        in->pad.Buttons |= PSP_CTRL_RIGHT;
    if (in->pad.Ly < STICK_LOW)
        in->pad.Buttons |= PSP_CTRL_UP;
    else if (in->pad.Ly > STICK_HIGH)
        in->pad.Buttons |= PSP_CTRL_DOWN;
    in->pressed = in->pad.Buttons & ~last_buttons;
    in->released = ~in->pad.Buttons & last_buttons;
    last_buttons = in->pad.Buttons;
}
