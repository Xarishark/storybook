/* The CONTAINER STORE of the game (included by runtime/nvn_vk_m4.c; not a build unit of its own): the game's shader
 * archives copied out of its data into `dir`, so prep_main can make their pipelines before the game draws with them.
 * While a build is under way the folder holds "store_building.txt"; a start that finds it builds again.
 * The store: every entry whose archive or name holds "shader" (root_000.pkz: shader.dat, shadereff*.dat, ...;
 * shader_000.pkz: shader/variation/*.dat), decoded by the game's own Oodle decoder (pkz_dump.c) and written by base
 * name; prep_main walks them with dat_walk. Returns 1 when every one was written; the building marker stays otherwise. */
#include "hostrt.h"
int pkz_dump(const char *out, char **filters, int nfilters, int flat);
static int vks_build_pkz(const char *dir) {
    char mark[400], *filter = "shader";
    snprintf(mark, sizeof mark, "%s/store_building.txt", dir);
    CreateDirectoryA("../cache", NULL); CreateDirectoryA(dir, NULL);
    FILE *f = fopen(mark, "wb");
    if (!f) { printf("nvn_vk_store: the folder %s cannot be written: no container store\n", dir); return 0; }
    fputs("the container store is being written\n", f); fclose(f);
    if (pkz_dump(dir, &filter, 1, 1)) { printf("nvn_vk_store: the shader archives of the game's data could not all be read (pkz-dump lines above): the next start tries again\n"); return 0; }
    DeleteFileA(mark);
    return 1;
}
