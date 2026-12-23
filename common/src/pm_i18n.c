#include <string.h>
#include "pspmin.h"

static int english;

void pm_i18n_set(const char *code)
{
    english = (code && (code[0] == 'e' || code[0] == 'E')) ? 1 : 0;
}

const char *pm_i18n_code(void)
{
    return english ? "en" : "ru";
}

const char *pm_t(const char *ru, const char *en)
{
    return english ? en : ru;
}
