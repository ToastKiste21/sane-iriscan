/* Sorgt dafuer, dass Originalmodule ihre eigenen Symbole (libjpeg) benutzen. */
#define _GNU_SOURCE
#include <dlfcn.h>
void *dlopen(const char *f, int m) {
    static void *(*echt)(const char *, int);
    if (!echt) echt = (void *(*)(const char *, int))dlsym(RTLD_NEXT, "dlopen");
    return echt(f, m | (f ? RTLD_DEEPBIND : 0));
}
