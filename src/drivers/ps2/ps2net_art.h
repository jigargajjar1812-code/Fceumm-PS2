#ifndef PS2NET_ART_H
#define PS2NET_ART_H

#include <stddef.h>

/* Network initialization states */
#define NET_ART_UNINIT   0
#define NET_ART_READY    1
#define NET_ART_OFFLINE  2

/* Lazily loads netman/smap IRX modules and brings up Ethernet + DHCP.
 * Safe to call repeatedly; if force_retry is 0, a previous offline failure
 * returns immediately without blocking. */
int PS2NetArt_Init(int force_retry, char *status, size_t status_sz);

/* Returns 1 when Ethernet + DHCP are up and ready. */
int PS2NetArt_IsReady(void);

/* Fetches box art for rom_stem from Settings.art_server_url and saves it to
 * <save_dir>/art/<rom_stem>.jpg or .png.
 * Returns 1 on success (out_path filled), 0 on failure/miss (status filled). */
int PS2NetArt_FetchArt(const char *rom_stem,
                       const char *save_dir,
                       char *out_path,
                       size_t out_sz,
                       char *status,
                       size_t status_sz,
                       int force_retry);

/* Clears the in-memory cache of failed/missing ROM art lookups. */
void PS2NetArt_ClearMissCache(void);

/* Shuts down PS2IP / NetMan if initialized. */
void PS2NetArt_Shutdown(void);

#endif /* PS2NET_ART_H */
