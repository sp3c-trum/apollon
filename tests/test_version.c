#include <stdio.h>
#include <string.h>

#include <yyjson.h>

#include "version.h"

#define CHECK(cond)                                                                                \
    do {                                                                                           \
        if (!(cond)) {                                                                             \
            fprintf(stderr, "%s:%d: niespełnione: %s\n", __FILE__, __LINE__, #cond);               \
            return 1;                                                                              \
        }                                                                                          \
    } while (0)

int main(void)
{
    CHECK(strlen(APOLLON_VERSION) > 0);

    /* Dowód, że subprojekt yyjson linkuje się i działa pod sanitizerami. */
    const char *json = "{\"v\":1}";
    yyjson_doc *doc = yyjson_read(json, strlen(json), 0);
    CHECK(doc != NULL);

    yyjson_val *v = yyjson_obj_get(yyjson_doc_get_root(doc), "v");
    int ok = v != NULL && yyjson_get_int(v) == 1;
    yyjson_doc_free(doc);
    CHECK(ok);

    return 0;
}
