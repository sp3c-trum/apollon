/* Listy skoków są tylko na Windowsie. */
#include "platform/jump_list.h"

int platform_app_id_set(const char *app_id)
{
    (void)app_id;
    return PLATFORM_ERR_UNSUPPORTED;
}

int platform_jump_list_write(void *user, const platform_jump_list *list, char ***removed)
{
    (void)user;
    (void)list;
    *removed = NULL;
    return PLATFORM_ERR_UNSUPPORTED;
}

int platform_jump_list_delete(const char *app_id)
{
    (void)app_id;
    return PLATFORM_ERR_UNSUPPORTED;
}
