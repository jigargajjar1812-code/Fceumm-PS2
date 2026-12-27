#ifndef PS2ART_H
#define PS2ART_H

#include <stddef.h>
#include <gsKit.h>

/* Returns 1 if filename ends with a supported NES ROM extension (.nes/.zip/.fds/.unf/.unif). */
int PS2Art_IsRomFile(const char *filename);

/* Copies filename without its extension into stem_out. */
void PS2Art_GetRomStem(const char *filename, char *stem_out, size_t stem_sz);

/* Marks the single reusable GS VRAM slot dirty (call after init_custom_screen / gsKit_vram_clear). */
void PS2Art_MarkVramDirty(void);

/* Clears the currently loaded box art image (shows placeholder). */
void PS2Art_ClearImage(void);

/* Searches local cache locations for cached box art for rom_stem.
 * Returns 1 if found and out_path filled, else 0. */
int PS2Art_FindCached(const char *save_dir,
                      const char *rom_dir,
                      const char *rom_stem,
                      char *out_path,
                      size_t out_sz);

/* Loads a local .jpg or .png file into the single reusable 256x256 GS texture slot.
 * Returns 1 on success, 0 on failure. */
int PS2Art_LoadImageFile(GSGLOBAL *gsGlobal, const char *filepath);

/* Draws the box art preview panel at [x1..x2, y1..y2] inside the ROM browser. */
void PS2Art_DrawPanel(GSGLOBAL *gsGlobal,
                      int x1, int y1, int x2, int y2,
                      const char *status_text,
                      int autofetch_on,
                      u64 frame_color,
                      u64 text_color,
                      u64 highlight_color);

#endif /* PS2ART_H */
