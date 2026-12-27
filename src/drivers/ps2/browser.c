#include <stdio.h>
#include <ctype.h>
#include <fileio.h>
#include <fileXio.h>
#include <fileXio_rpc.h>
#include <libhdd.h>
#include <io_common.h>
#include <sys/fcntl.h>
#include <sys/stat.h>
#include <libpad.h>
#include <dmaKit.h>
#include <gsKit.h>
#ifdef CDSUPPORT
#include <cdvd_rpc.h>
//#include <SMS_CDVD.h>
//#include "../smscdvd/iop/SMSCDVD/SMSCDVD.h"
#include "cd/cd.h"
#endif

#include <kernel.h>
#include "ps2fceu.h"
#include "ps2art.h"
#include "ps2net_art.h"


extern vars Settings;
extern skin FCEUSkin;

/************************************/
/* gsKit Variables                  */
/************************************/
extern GSGLOBAL *gsGlobal;
extern GSTEXTURE BG_TEX;

/************************************/
/* Pad Variables                    */
/************************************/
extern u32 old_pad[4];
static struct padButtonStatus buttons[2];

int oldselect = -1;
s8 selected = 0;
u8 selected_dir = 0;
static u8 art_fetch_req = 0;
static u8 search_open_req = 0;
static u8 search_clear_req = 0;
extern int FONT_HEIGHT;
extern int FONT_WIDTH;
char path[4096] = "path";
int needed_path[2] = { -1, -1 };
extern char mpartitions[4][256];
static u16 history[20]; // 20 levels should be enough
u8 h = 0;
static int first_file_index;

#define FILEENTRY_SIZE 2048

extern int Browser_Menu();

static inline char* strzncpy(char *d, const char *s, size_t l) { d[0] = 0; return strncat(d, s, l); }

static int comp_entries_by_filename(const void *elem1, const void *elem2)
{
    return strcmp(((entries*)elem1)->filename, ((entries*)elem2)->filename);
}

char* browseup(char *path)
{
    char *temp;

    if ((temp = strrchr(path, '/')) != NULL) { // temp = address of first / path equals mc0:/folder/folder/
        printf("There is a /\n");
        *temp = 0; // Stores (\0) at address of first / and path equals mc0:/folder/folder
        if ((temp = strrchr(path, '/')) != NULL) { // temp = address of second /
            printf("There is a /\n");
            temp++; // Adjusts address to after second /
            *temp = 0; // Stores 0 at address after second / and path now equals mc0:/folder/ or mc0:
        }
        else {
            path[0] = 0; // Sets the first char in path to \0
            printf("There is no /\n");
            strcpy(path, "path");
        }
    }
    else {
        path[0] = 0;
        strcpy(path, "path");
    }

    return path;
}

int RomBrowserInput(int files_too, int inside_menu)
{
    // Was easier just to c&p and replace port with 0
    int ret[2];
    u32 paddata[2];
    u32 new_pad[2];
    u16 slot = 0;
    ret[1] = 0;

    // Check to see if pads are disconnected
    ret[0] = padGetState(0, slot);
    if ((ret[0] != PAD_STATE_STABLE) && (ret[0] != PAD_STATE_FINDCTP1)) {
        if (ret[0] == PAD_STATE_DISCONN) {
            printf("Pad(%d, %d) is disconnected\n", 0, slot);
        }
        ret[0] = padGetState(0, slot);
    }
    ret[0] = padRead(0, slot, &buttons[0]); // port, slot, buttons
    if (ret[0] != 0) {
        paddata[0]= 0xffff ^ buttons[0].btns;
        new_pad[0] = paddata[0] & ~old_pad[0]; // Buttons pressed AND NOT buttons previously pressed
        old_pad[0] = paddata[0];


        if (new_pad[0] & PAD_LEFT) {

        }
        if (new_pad[0] & PAD_DOWN) {
            ret[1] = 1;
        }
        if (new_pad[0] & PAD_RIGHT) {

        }
        if (new_pad[0] & PAD_UP) {
                ret[1] = -1;
        }
        if ((new_pad[0] & PAD_SELECT) && !inside_menu) {
            ret[0] = Browser_Menu();
            if (ret[0] == 1) {
                oldselect = -3;
            }
            else if (ret[0] == 2) {
                oldselect = -2;
            }
            else {
                oldselect = -1;
            }
        }
        if (new_pad[0] & PAD_TRIANGLE) {
            oldselect = -4;
        }
        if (new_pad[0] & PAD_CIRCLE) {
            selected = 1;
        }
        if ((new_pad[0] & PAD_START) && inside_menu && !files_too) {
            selected_dir = 1;
        }
        if ((new_pad[0] & PAD_R1) && !inside_menu) {
            art_fetch_req = 1;
        }
        if ((new_pad[0] & PAD_SQUARE) && !inside_menu) {
            search_open_req = 1;
        }
        if ((new_pad[0] & PAD_CROSS) && !inside_menu) {
            search_clear_req = 1;
        }
    }
  return ret[1];
}

#ifdef CDSUPPORT
int listcdvd(const char *path, entries *FileEntry) {
    static struct TocEntry TocEntryList[FILEENTRY_SIZE];
    char dir[1025];
    int i, n, t;

    strcpy(dir, &path[5]);
    // Directories first...

    CDVD_FlushCache();
    n = CDVD_GetDir(dir, NULL, CDVD_GET_DIRS_ONLY, TocEntryList, FILEENTRY_SIZE, dir);

    strcpy(FileEntry[0].filename, "..");
    strcpy(FileEntry[0].displayname, "..");
    FileEntry[0].dircheck = 1;
    t = 1;

    for (i = 0; i < n; i++) {
        if (TocEntryList[i].fileProperties & 0x02 && (!strcmp(
                TocEntryList[i].filename, ".") || !strcmp(
                        TocEntryList[i].filename, "..")))
            continue; // Skip pseudopaths "." and ".."

        FileEntry[t].dircheck = 1;
        strcpy(FileEntry[t].filename, TocEntryList[i].filename);
        strzncpy(FileEntry[t].displayname, FileEntry[t].filename, 63);
        t++;

        if (t >= FILEENTRY_SIZE - 2) {
            break;
        }
    }

    qsort(FileEntry, t, sizeof(entries), comp_entries_by_filename);
    first_file_index = t;

    // Now files only

    CDVD_FlushCache();
    n = CDVD_GetDir(dir, NULL, CDVD_GET_FILES_ONLY, TocEntryList, FILEENTRY_SIZE, dir);

    for (i = 0; i < n; i++) {
        if (TocEntryList[i].fileProperties & 0x02 && (!strcmp(
                TocEntryList[i].filename, ".") || !strcmp(
                        TocEntryList[i].filename, "..")))
            continue; // Skip pseudopaths "." and ".."

        FileEntry[t].dircheck = 0;
        strcpy(FileEntry[t].filename, TocEntryList[i].filename);
        strzncpy(FileEntry[t].displayname, FileEntry[t].filename, 63);
        t++;

        if (t >= FILEENTRY_SIZE - 2) {
            break;
        }
    }

    qsort(FileEntry + first_file_index, t - first_file_index, sizeof(entries), comp_entries_by_filename);

    return t;
}
#endif

int listdir(char *path, entries *FileEntry, int files_too)
{
    int dd, n = 0;
    fio_dirent_t buf;

    if (!(strchr(path, '/'))) { // If path is not valid then load default device menu
        strcpy(FileEntry[0].displayname, "mc0:");
        strcpy(FileEntry[1].displayname, "mc1:");
        strcpy(FileEntry[2].displayname, "mass:");
        strcpy(FileEntry[3].displayname, "hdd0:");
        strcpy(FileEntry[4].displayname, "cdfs:");
        strcpy(FileEntry[0].filename, "mc0:/");
        strcpy(FileEntry[1].filename, "mc1:/");
        strcpy(FileEntry[2].filename, "mass:/");
        strcpy(FileEntry[3].filename, "hdd0:/");
        strcpy(FileEntry[4].filename, "cdfs:/");
        FileEntry[0].dircheck = 1;
        FileEntry[1].dircheck = 1;
        FileEntry[2].dircheck = 1;
        FileEntry[3].dircheck = 1;
        n = 4;
#ifdef CDSUPPORT
        FileEntry[4].dircheck = 1;
        n = 5;
    }
    else if (!strncmp(path, "cdfs", 4)) {
        n = listcdvd(path, FileEntry);
#endif
    }
    else { // It has a /
        dd = fioDopen(path);
        if (dd < 0) {
            printf("Didn't open!\n");
            return 0;
        }
        else {
            printf("Directory opened!\n");
            // Adds pseudo folder .. to every folder opened as mass: reported none but mc0: did
            strcpy(FileEntry[0].filename, "..");
            strcpy(FileEntry[0].displayname, "..");
            FileEntry[0].dircheck = 1;
            n = 1;
            while (fioDread(dd, &buf) > 0) {
                if (n > FILEENTRY_SIZE - 2) { break; }
                if ((FIO_SO_ISDIR(buf.stat.mode)) && (!strcmp(buf.name, ".") || !strcmp(buf.name, "..")))
                    continue; // Makes sure no .. or .'s are listed since it's already there
                if (FIO_SO_ISDIR(buf.stat.mode)) {
                    FileEntry[n].dircheck = 1;
                    strcpy(FileEntry[n].filename, buf.name);
                    strzncpy(FileEntry[n].displayname, FileEntry[n].filename, 63);
                    n++;
                    if (n >= FILEENTRY_SIZE - 2)
                        break;
                }
            }
            if (dd >= 0) {
                fioDclose(dd);
                printf("Directory closed!\n");
            }
            qsort(FileEntry, n, sizeof(entries), comp_entries_by_filename);
            if (files_too) {
                first_file_index = n;
                dd = 0;
                dd = fioDopen(path);
                while (fioDread(dd, &buf) > 0) {
                    if (n > FILEENTRY_SIZE - 2) { break; }
                    if (FIO_SO_ISREG(buf.stat.mode)) {
                        FileEntry[n].dircheck = 0;
                        strcpy(FileEntry[n].filename, buf.name);
                        strzncpy(FileEntry[n].displayname, FileEntry[n].filename, 63);
                        n++;
                    }
                }
                if (dd >= 0) {
                    fioDclose(dd);
                    printf("Directory closed!\n");
                }
                qsort(FileEntry + first_file_index, n - first_file_index, sizeof(entries), comp_entries_by_filename);
            }

        }
        printf("listdir path = %s\n", path);
    }
    printf("listdir path = %s\n", path);
    return n;
}

int listpfs(char *path, entries *FileEntry, int files_too)
{
    int dd, n = 0;
    iox_dirent_t buf;

    if (!(strchr(path, '/'))) { // If path is not valid then load default device menu
        strcpy(FileEntry[0].displayname, "mc0:");
        strcpy(FileEntry[1].displayname, "mc1:");
        strcpy(FileEntry[2].displayname, "mass:");
        strcpy(FileEntry[3].displayname, "hdd0:");
        strcpy(FileEntry[4].displayname, "cdfs:");
        strcpy(FileEntry[0].filename, "mc0:/");
        strcpy(FileEntry[1].filename, "mc1:/");
        strcpy(FileEntry[2].filename, "mass:/");
        strcpy(FileEntry[3].filename, "hdd0:/");
        strcpy(FileEntry[4].filename, "cdfs:/");
        FileEntry[0].dircheck = 1;
        FileEntry[1].dircheck = 1;
        FileEntry[2].dircheck = 1;
        FileEntry[3].dircheck = 1;
        n = 4;
#ifdef CDSUPPORT
        FileEntry[4].dircheck = 1;
        n = 5;
    }
    else if (!strncmp(path, "cdfs", 4)) {
        n = listcdvd(path, FileEntry);
#endif
    }
    else {
        if ((dd = fileXioDopen(path)) < 0) {
            printf("Didn't open!\n");
            return 0;
        }
        else {
            printf("Directory opened!\n");
            // Adds pseudo folder .. to every folder opened as mass: reported none but mc0: did
            strcpy(FileEntry[0].filename, "..");
            strcpy(FileEntry[0].displayname, "..");
            FileEntry[0].dircheck = 1;
            n = 1;
            while (fileXioDread(dd, &buf) > 0) {
                if (buf.stat.mode & FIO_S_IFDIR && (!strcmp(buf.name, ".") || !strcmp(buf.name, "..")))
                    continue;
                if (buf.stat.mode & FIO_S_IFDIR) {
                    FileEntry[n].dircheck = 1;
                    strcpy(FileEntry[n].filename, buf.name);
                    strzncpy(FileEntry[n].displayname, FileEntry[n].filename, 63);
                    n++;
                }

                if (n > FILEENTRY_SIZE - 2) { break; }
            }
            if (dd > 0) {
                fileXioDclose(dd);
                printf("Directory closed!\n");
            }
            qsort(FileEntry, n, sizeof(entries), comp_entries_by_filename);
            if (files_too) {
                first_file_index = n;
                dd = 0;
                dd = fileXioDopen(path);
                while (fileXioDread(dd, &buf) > 0) {
                    if (buf.stat.mode & FIO_S_IFREG) {
                        FileEntry[n].dircheck = 0;
                        strcpy(FileEntry[n].filename, buf.name);
                        strzncpy(FileEntry[n].displayname, FileEntry[n].filename, 63);
                        n++;
                    }
                    if (n > FILEENTRY_SIZE - 2) { break; }
                }
                if (dd >= 0) {
                    fileXioDclose(dd);
                    printf("Directory closed!\n");
                }
                qsort(FileEntry + first_file_index, n - first_file_index, sizeof(entries), comp_entries_by_filename);
            }
        }
    }
    return n;
}

int listpartitions(entries *FileEntry)
{
    printf("List Partitions\n");

    iox_dirent_t hddEnt;
    int hddFd;
    int n = 0;

    strcpy(FileEntry[n].filename, "..");
    strcpy(FileEntry[n].displayname, "..");
    FileEntry[n].dircheck = 1;
    n = 1;

    if ((hddFd = fileXioDopen("hdd0:")) < 0)
        return 0;

    while (fileXioDread(hddFd, &hddEnt) > 0) {
        if (n >= 500)
            break;
        if ((hddEnt.stat.attr != ATTR_MAIN_PARTITION) || (hddEnt.stat.mode != FS_TYPE_PFS))
            continue;

        // Patch this to see if new CB versions use valid PFS format
        // NB: All CodeBreaker versions up to v9.3 use invalid formats
        if (!strncmp(hddEnt.name, "PP.", 3)) {
        int len = strlen(hddEnt.name);
        if (!strcmp(hddEnt.name + len - 4, ".PCB"))
            continue;
        }

        if (!strncmp(hddEnt.name, "__", 2)   &&
            strcmp(hddEnt.name, "__boot")    &&
            strcmp(hddEnt.name, "__net")     &&
            strcmp(hddEnt.name, "__system")  &&
            strcmp(hddEnt.name, "__sysconf") &&
            strcmp(hddEnt.name, "__common"))
            continue;

        strcpy(FileEntry[n].filename, hddEnt.name);
        strzncpy(FileEntry[n].displayname, hddEnt.name, 63);
        FileEntry[n].dircheck = 1;
        n++;
    }
    fileXioDclose(hddFd);

    return n;
}

char *partname(char *d, const char *hdd_path)
{
    char *temp1; // First '/'
    char *temp2; // Second '/'

    temp1 = strchr(hdd_path, '/');
    temp1++;
    temp2 = temp1;

    while (*temp2 != '/') { temp2++; }

    memcpy(d, temp1, temp2 - temp1);

    d[temp2 - temp1] = 0;

    return d;
}

void unmountPartition(int pfs_number)
{
    char pfs_str[6];

    sprintf(pfs_str, "pfs%d:", pfs_number);

    fileXioUmount(pfs_str);

}

int mountPartition(char *name)
{
    int i;
    char pfs_str[6];
    char partition[256];

    partname(partition, name);

    for (i = 0; i < 3; i++) {
        printf("Mounted Partition %d: %s\n", i, mpartitions[i]);
        if (!strcmp(mpartitions[i], partition)) {
            printf("%s already mounted at pfs%d:!\n", partition, i);
            return i;
        }
    }

    for (i = 0; i < 3; i++) { // Check for empty entry and mount there
        if (mpartitions[i][0] == 0) {
            strcpy(mpartitions[i], partition); // Fill entry
            sprintf(pfs_str, "pfs%d:", i);
            sprintf(name, "hdd0:%s", partition);
            printf("mount %s to %s\n", name, pfs_str);
            if (fileXioMount(pfs_str, name, FIO_MT_RDWR) >= 0) {
                printf("mount success\n");
                return i;
            }
            else {
                mpartitions[i][0] = 0;
                printf("mount error\n");
                return -1;
            }
        }
    }
    // Control reached past for-loop so manually mount at pfs3:
    unmountPartition(3);
    strcpy(mpartitions[3], partition); // Fill entry
    sprintf(pfs_str, "pfs%d:", 3);
    sprintf(name, "hdd0:%s", partition);
    if (fileXioMount(pfs_str, name, FIO_MT_RDWR) >= 0) {
        printf("mount success\n");
        return 3;
    }
    else {
        printf("mount error\n");
        return -1;
    }
}

static volatile int g_art_alarm_fired = 0;
static int g_art_alarm_gen = 0;
static volatile int g_art_alarm_cur_gen = 0;
static s32 g_art_alarm_id = -1;

static void art_debounce_cb(s32 alarm_id, u16 time, void *common)
{
    int gen = *(int *)common;
    (void)alarm_id;
    (void)time;
    if (gen == g_art_alarm_cur_gen) {
        g_art_alarm_fired = 1;
        g_art_alarm_id = -1;
    }
}

static void art_cancel_debounce(void)
{
    g_art_alarm_cur_gen++;
    g_art_alarm_fired = 0;
    if (g_art_alarm_id >= 0) {
        ReleaseAlarm(g_art_alarm_id);
        g_art_alarm_id = -1;
    }
}

static void art_arm_debounce(void)
{
    u16 ticks;
    art_cancel_debounce();
    g_art_alarm_gen = g_art_alarm_cur_gen;
    /* ~400ms pause before auto-fetching missing box art */
    ticks = (u16)(400 * ((Settings.display == 2) ? 31 : 16));
    g_art_alarm_id = SetAlarm(ticks, art_debounce_cb, &g_art_alarm_gen);
}

static int str_contains_ci(const char *hay, const char *needle)
{
    size_t nlen;
    const char *p;

    if (!needle || !needle[0])
        return 1;
    if (!hay || !hay[0])
        return 0;

    nlen = strlen(needle);
    for (p = hay; *p; p++) {
        size_t i;
        for (i = 0; i < nlen; i++) {
            if (!p[i])
                return 0;
            if (tolower((unsigned char)p[i]) != tolower((unsigned char)needle[i]))
                break;
        }
        if (i == nlen)
            return 1;
    }
    return 0;
}

static int count_search_matches(entries *FileEntry, int n, const char *query)
{
    int i, count = 0;
    for (i = 0; i < n; i++) {
        if (!strcmp(FileEntry[i].filename, ".."))
            continue;
        if (str_contains_ci(FileEntry[i].filename, query))
            count++;
    }
    return count;
}

static void rebuild_search_filter(entries *FileEntry,
                                  int n,
                                  int first_file,
                                  const char *query,
                                  int *vis_idx,
                                  int *vis_n_out,
                                  int *vis_first_out)
{
    int i;
    int vn = 0;
    int vf = FILEENTRY_SIZE;

    if (!query || !query[0]) {
        for (i = 0; i < n; i++)
            vis_idx[i] = i;
        *vis_n_out = n;
        *vis_first_out = first_file;
        return;
    }

    for (i = 0; i < n; i++) {
        if (!strcmp(FileEntry[i].filename, ".."))
            continue;
        if (str_contains_ci(FileEntry[i].filename, query)) {
            if (!FileEntry[i].dircheck && vf == FILEENTRY_SIZE)
                vf = vn;
            vis_idx[vn++] = i;
        }
    }
    *vis_n_out = vn;
    *vis_first_out = vf;
}

static void draw_kb_box(GSGLOBAL *gsGlobal, int x1, int y1, int x2, int y2, int t, int z, u64 col)
{
    gsKit_prim_sprite(gsGlobal, (float)x1, (float)y1, (float)x2, (float)(y1 + t), z, col);
    gsKit_prim_sprite(gsGlobal, (float)x1, (float)y1, (float)(x1 + t), (float)y2, z, col);
    gsKit_prim_sprite(gsGlobal, (float)(x2 - t), (float)y1, (float)x2, (float)y2, z, col);
    gsKit_prim_sprite(gsGlobal, (float)x1, (float)(y2 - t), (float)x2, (float)y2, z, col);
}

static void run_search_keyboard(entries *FileEntry, int n, char *query, size_t query_sz)
{
    static const char rows[4][10] = {
        { '1','2','3','4','5','6','7','8','9','0' },
        { 'A','B','C','D','E','F','G','H','I','J' },
        { 'K','L','M','N','O','P','Q','R','S','T' },
        { 'U','V','W','X','Y','Z','-','\'','!','&' }
    };
    static const char *actions[4] = { "SPACE", "DEL", "CLR", "OK" };
    int cur_r = 1;
    int cur_c = 0;
    int dirty = 1;
    int compact = (gsGlobal->Height < 300) ? 1 : 0;
    int kb_w = 380;
    int row_h = compact ? 19 : 26;
    int kb_h = compact ? 196 : 238;
    int kx1 = (gsGlobal->Width - kb_w) / 2;
    int ky1 = (gsGlobal->Height - kb_h) / 2;
    int kx2 = kx1 + kb_w;
    int ky2 = ky1 + kb_h;
    int grid_y = ky1 + (compact ? 60 : 72);
    int grid_x = kx1 + 20;
    int cell_w = 34;

    art_cancel_debounce();

    while (1) {
        int r, c;
        u32 paddata, new_pad;

        if (dirty) {
            char qbuf[80];
            char mbuf[48];
            int matches = count_search_matches(FileEntry, n, query);

            gsKit_clear(gsGlobal, GS_SETREG_RGBAQ(0x00, 0x00, 0x00, 0x00, 0x00));
            gsKit_prim_sprite(gsGlobal, (float)kx1, (float)ky1, (float)kx2, (float)ky2,
                              1, GS_SETREG_RGBA(0x10, 0x10, 0x1E, 0x00));
            draw_kb_box(gsGlobal, kx1, ky1, kx2, ky2, 3, 2, FCEUSkin.frame);

            printXY("Search NES Games", kx1 + 16, ky1 + 8, 4, FCEUSkin.highlight, 1, 0);
            snprintf(mbuf, sizeof(mbuf), "Matches: %d", matches);
            printXY(mbuf, kx2 - 16 - ((int)strlen(mbuf) * FONT_WIDTH), ky1 + 8, 4, FCEUSkin.textcolor, 1, 0);

            /* Query input box */
            {
                int qb_y1 = ky1 + (compact ? 26 : 32);
                int qb_y2 = qb_y1 + (compact ? 24 : 28);
                gsKit_prim_sprite(gsGlobal, (float)(kx1 + 14), (float)qb_y1,
                                  (float)(kx2 - 14), (float)qb_y2,
                                  2, GS_SETREG_RGBA(0x20, 0x20, 0x32, 0x00));
                draw_kb_box(gsGlobal, kx1 + 14, qb_y1, kx2 - 14, qb_y2, 1, 3, FCEUSkin.frame);
                snprintf(qbuf, sizeof(qbuf), "%s_", query);
                printXY(qbuf, kx1 + 22, qb_y1 + (compact ? 4 : 6), 4, FCEUSkin.textcolor, 1, 0);
            }

            /* 4x10 character grid */
            for (r = 0; r < 4; r++) {
                int ry = grid_y + r * row_h;
                for (c = 0; c < 10; c++) {
                    char ch[2];
                    int rx = grid_x + c * cell_w;
                    int is_cur = (cur_r == r && cur_c == c);
                    ch[0] = rows[r][c];
                    ch[1] = '\0';
                    if (is_cur) {
                        gsKit_prim_sprite(gsGlobal, (float)rx, (float)ry,
                                          (float)(rx + cell_w - 4), (float)(ry + row_h - 3),
                                          2, GS_SETREG_RGBA(0x40, 0x48, 0x70, 0x00));
                        draw_kb_box(gsGlobal, rx, ry, rx + cell_w - 4, ry + row_h - 3, 1, 3, FCEUSkin.highlight);
                    }
                    else {
                        gsKit_prim_sprite(gsGlobal, (float)rx, (float)ry,
                                          (float)(rx + cell_w - 4), (float)(ry + row_h - 3),
                                          2, GS_SETREG_RGBA(0x1C, 0x1C, 0x2C, 0x00));
                    }
                    printXY(ch, rx + 11, ry + (compact ? 2 : 4), 4,
                            is_cur ? FCEUSkin.highlight : FCEUSkin.textcolor, 1, 0);
                }
            }

            /* Action row: SPACE, DEL, CLR, OK */
            {
                int ay = grid_y + 4 * row_h + (compact ? 2 : 4);
                int aw = 82;
                int gap = 4;
                for (c = 0; c < 4; c++) {
                    int ax = grid_x + c * (aw + gap);
                    int is_cur = (cur_r == 4 && cur_c == c);
                    int label_x = ax + (aw - ((int)strlen(actions[c]) * FONT_WIDTH)) / 2;
                    if (is_cur) {
                        gsKit_prim_sprite(gsGlobal, (float)ax, (float)ay,
                                          (float)(ax + aw), (float)(ay + row_h - 3),
                                          2, GS_SETREG_RGBA(0x40, 0x48, 0x70, 0x00));
                        draw_kb_box(gsGlobal, ax, ay, ax + aw, ay + row_h - 3, 1, 3, FCEUSkin.highlight);
                    }
                    else {
                        gsKit_prim_sprite(gsGlobal, (float)ax, (float)ay,
                                          (float)(ax + aw), (float)(ay + row_h - 3),
                                          2, GS_SETREG_RGBA(0x24, 0x24, 0x38, 0x00));
                    }
                    printXY(actions[c], label_x, ay + (compact ? 2 : 4), 4,
                            is_cur ? FCEUSkin.highlight : FCEUSkin.textcolor, 1, 0);
                }
            }

            printXY("O:Type SQ:Del R1:Spc START:OK TR:Back",
                    kx1 + 18, ky2 - (compact ? 20 : 24), 4,
                    GS_SETREG_RGBA(0xC0, 0xC0, 0xD8, 0x00), 1, 0);

            DrawScreen(gsGlobal);
            dirty = 0;
        }

        padGetState(0, 0);
        if (padRead(0, 0, &buttons[0]) == 0)
            continue;
        paddata = 0xffff ^ buttons[0].btns;
        new_pad = paddata & ~old_pad[0];
        old_pad[0] = paddata;

        if (new_pad & PAD_UP) {
            cur_r--;
            if (cur_r < 0) cur_r = 4;
            if (cur_r == 4 && cur_c > 3) cur_c = cur_c * 4 / 10;
            dirty = 1;
        }
        if (new_pad & PAD_DOWN) {
            cur_r++;
            if (cur_r > 4) cur_r = 0;
            if (cur_r == 4 && cur_c > 3) cur_c = cur_c * 4 / 10;
            dirty = 1;
        }
        if (new_pad & PAD_LEFT) {
            int maxc = (cur_r == 4) ? 4 : 10;
            cur_c--;
            if (cur_c < 0) cur_c = maxc - 1;
            dirty = 1;
        }
        if (new_pad & PAD_RIGHT) {
            int maxc = (cur_r == 4) ? 4 : 10;
            cur_c++;
            if (cur_c >= maxc) cur_c = 0;
            dirty = 1;
        }
        if (new_pad & PAD_SQUARE) {
            size_t l = strlen(query);
            if (l > 0) {
                query[l - 1] = '\0';
                dirty = 1;
            }
        }
        if (new_pad & PAD_R1) {
            size_t l = strlen(query);
            if (l + 1 < query_sz) {
                query[l] = ' ';
                query[l + 1] = '\0';
                dirty = 1;
            }
        }
        if (new_pad & PAD_SELECT) {
            query[0] = '\0';
            dirty = 1;
        }
        if (new_pad & PAD_START) {
            break;
        }
        if (new_pad & PAD_TRIANGLE) {
            break;
        }
        if (new_pad & PAD_CIRCLE) {
            size_t l = strlen(query);
            if (cur_r < 4) {
                if (l + 1 < query_sz) {
                    query[l] = rows[cur_r][cur_c];
                    query[l + 1] = '\0';
                    dirty = 1;
                }
            }
            else {
                if (cur_c == 0) { /* SPACE */
                    if (l + 1 < query_sz) {
                        query[l] = ' ';
                        query[l + 1] = '\0';
                        dirty = 1;
                    }
                }
                else if (cur_c == 1) { /* DEL */
                    if (l > 0) {
                        query[l - 1] = '\0';
                        dirty = 1;
                    }
                }
                else if (cur_c == 2) { /* CLR */
                    query[0] = '\0';
                    dirty = 1;
                }
                else if (cur_c == 3) { /* OK */
                    break;
                }
            }
        }
    }
}

static void draw_browser_frame(entries *FileEntry,
                               int *vis_idx,
                               int vis_n,
                               int vis_first_file,
                               int selection,
                               int max_item,
                               int menu_id,
                               int menu_x1,
                               int menu_y1,
                               int menu_x2,
                               int menu_y2,
                               int text_line,
                               int *list_offset_p,
                               const char *art_status,
                               const char *search_query)
{
    int i;
    int list_offset;
    int art_x1 = menu_x2 - 206;
    int art_y1 = text_line;
    int art_x2 = menu_x2 - 10;
    int art_y2 = menu_y2 - 10;
    int max_name_chars = 63;
    int filter_active = (menu_id == 0 && search_query && search_query[0] != '\0');
    int list_bottom = filter_active ? (menu_y2 - FONT_HEIGHT * 2 - 4) : (menu_y2 - FONT_HEIGHT);

    if (menu_id == 0) {
        int list_right = art_x1 - 8;
        int avail_px = list_right - (menu_x1 + 10 + FONT_WIDTH * 2);
        if (avail_px > FONT_WIDTH)
            max_name_chars = avail_px / FONT_WIDTH;
        if (max_name_chars > 63)
            max_name_chars = 63;
    }

    gsKit_clear(gsGlobal, GS_SETREG_RGBAQ(0x00, 0x00, 0x00, 0x00, 0x00));
    browser_primitive("FCEUltra PS2 B0.93 [x.3.3]", "Browser", &BG_TEX, menu_x1, menu_y1, menu_x2, menu_y2);

    list_offset = *list_offset_p;
    if (selection > max_item) {
        list_offset = text_line - (selection - max_item) * FONT_HEIGHT;
    }
    if (selection <= max_item) {
        list_offset = text_line;
    }
    *list_offset_p = list_offset;

    if (vis_n == 0 && filter_active) {
        printXY("No games match search", menu_x1 + 16, text_line + 16, 3, FCEUSkin.highlight, 1, 0);
        printXY("Press X to clear", menu_x1 + 16, text_line + 38, 3, FCEUSkin.textcolor, 1, 0);
    }

    for (i = 0; i < vis_n; i++) { // Display list
        int real_i = vis_idx[i];
        char name_buf[64];
        if (i*16+list_offset >= list_bottom) {
            continue;
        }
        if (i*16+list_offset < text_line) {
            continue;
        }

        // Draw folder/file icons
        if (i < vis_first_file) {
            drawChar(0x11C, menu_x1+10, i*16+list_offset, 4, GS_SETREG_RGBA(96, 96, 0, 0));
            drawChar(0x11C + 1, menu_x1+10 + FONT_WIDTH, i*16+list_offset, 4, GS_SETREG_RGBA(96, 96, 0, 0));
        }
        else {
            drawChar(0x120, menu_x1+10, i*16+list_offset, 4, GS_SETREG_RGBA(224, 224, 224, 0));
            drawChar(0x120 + 1, menu_x1+10 + FONT_WIDTH, i*16+list_offset, 4, GS_SETREG_RGBA(224, 224, 224, 0));
        }

        strzncpy(name_buf, FileEntry[real_i].displayname, (size_t)max_name_chars);
        if (i == selection) {
            printXY(name_buf, menu_x1+10 + FONT_WIDTH*2, i*16+list_offset, 2, FCEUSkin.highlight, 1, 0);
        }
        else {
            printXY(name_buf, menu_x1+10 + FONT_WIDTH*2, i*16+list_offset, 2, FCEUSkin.textcolor, 1, 0);
        }
    }

    if (filter_active) {
        char sbar[64];
        int bar_y1 = menu_y2 - FONT_HEIGHT - 8;
        int bar_x2 = art_x1 - 8;
        gsKit_prim_sprite(gsGlobal, (float)(menu_x1 + 8), (float)bar_y1,
                          (float)bar_x2, (float)(menu_y2 - 6),
                          3, GS_SETREG_RGBA(0x18, 0x1E, 0x30, 0x00));
        snprintf(sbar, sizeof(sbar), "Find:%s (%d) X:Clr", search_query, vis_n);
        if ((int)strlen(sbar) > (bar_x2 - menu_x1 - 16) / FONT_WIDTH) {
            int maxc = (bar_x2 - menu_x1 - 16) / FONT_WIDTH;
            if (maxc > 0 && maxc < (int)sizeof(sbar))
                sbar[maxc] = '\0';
        }
        printXY(sbar, menu_x1 + 12, bar_y1 + 1, 4, FCEUSkin.highlight, 1, 0);
    }

    if (menu_id == 0) {
        PS2Art_DrawPanel(gsGlobal, art_x1, art_y1, art_x2, art_y2,
                         art_status, Settings.art_autofetch,
                         FCEUSkin.frame, FCEUSkin.textcolor, FCEUSkin.highlight);
    }

    DrawScreen(gsGlobal);
}

char* Browser(int files_too, int menu_id)
{
    history[0] = 0;
    int drawn_screen = 0;
    int selection = history[h];
    int button_held = 0;
    int n = 0;
    int part_num = -1;
    int max_item = 21;

    if (menu_id == 1) {
        if (!strncmp(Settings.savepath, "pfs", 3))
            part_num = needed_path[1];
    }
    else if (menu_id == 2) {
        if (!strncmp(Settings.elfpath, "pfs", 3))
            part_num = needed_path[0];
    }

    int menu_x1 = gsGlobal->Width  * 0.05;
    int menu_y1 = gsGlobal->Height * 0.05;
    int menu_x2 = gsGlobal->Width  * 0.95;
    int menu_y2 = gsGlobal->Height * 0.95;
    int text_line = menu_y1 + 40;

    oldselect = -1;
    //entries FileEntry[FILEENTRY_SIZE]; // = malloc(sizeof(entries)*FILEENTRY_SIZE);
    entries *FileEntry = calloc(sizeof(entries), FILEENTRY_SIZE);
    int *vis_idx = calloc(sizeof(int), FILEENTRY_SIZE);
    int vis_n = 0;
    int vis_first_file = FILEENTRY_SIZE;
    char search_query[32] = "";

    int list_offset = text_line;

    // Switch to one shot drawing queue
    gsKit_mode_switch(gsGlobal, GS_ONESHOT);
    gsKit_queue_reset(gsGlobal->Os_Queue);
    gsGlobal->DrawOrder = GS_PER_OS; // Draw one shot objects last

    char oldpath[2048];
    strcpy(oldpath, "oldpath");

    char art_status[32] = "";
    char art_stem[128] = "";
    char art_cached_path[1280] = "";
    int art_has_cached = 0;
    int art_needs_redraw = 0;
    art_fetch_req = 0;
    search_open_req = 0;
    search_clear_req = 0;
    art_cancel_debounce();
    if (menu_id == 0) {
        PS2Art_MarkVramDirty();
        PS2Art_ClearImage();
    }

    while (1) { // List loop
        selection += RomBrowserInput(files_too, menu_id);

        if (drawn_screen == 1) { // Workaround for screenbuffer limitation in PAL mode
            init_custom_screen();
            if (menu_id == 0)
                PS2Art_MarkVramDirty();
            oldselect = -3;
        }

        if (old_pad[0] & PAD_DOWN) {
            button_held++;
            if (button_held >= 32767) {
                button_held = 32767;
                selection++;
            }
        }

        if (old_pad[0] & PAD_UP) {
            button_held++;
            if (button_held >= 32767) {
                button_held = 32767;
                selection--;
            }
        }
        if (!(old_pad[0] & PAD_UP) && !(old_pad[0] & PAD_DOWN)) {
            button_held = 0;
        }

        if (Settings.display == 0) {
            max_item = 21;
            if (gsGlobal->Interlace == GS_NONINTERLACED)
                max_item = 9;
        }
        else if (Settings.display == 1) {
            max_item = 25;
            if (gsGlobal->Interlace == GS_NONINTERLACED)
                max_item = 9;
        }
        else if (Settings.display == 2) {
            max_item = 23;
        }
        

        // Scan for direct commands from input function
        if (oldselect == -4) { //  Just pushed triangle so go up a dir
            // If path is in partition root AND current partition number is not needed
            if (!strcmp(path, "pfs0:/") || !strcmp(path, "pfs1:/") || !strcmp(path, "pfs2:/") || !strcmp(path, "pfs3:/")) {
                if (part_num != needed_path[0] || needed_path[1]) {
                    unmountPartition(part_num);
                    mpartitions[part_num][0] = 0;
                    strcpy(path, "hdd0:/");
                }
                else {
                    strcpy(path, "hdd0:/");
                }
            }
            else {
                strcpy(path, browseup(path));
            }
            if (h != 0)
                h = h - 1;
            selection = history[h];
            oldselect = selection + 1;
        }
        if (oldselect == -3) { // Reset browser dimensions
            menu_x1 = gsGlobal->Width  * 0.05;
            menu_y1 = gsGlobal->Height * 0.05;
            menu_x2 = gsGlobal->Width  * 0.95;
            menu_y2 = gsGlobal->Height * 0.95;
            text_line = menu_y1 + 40;
            if (menu_id == 0)
                PS2Art_MarkVramDirty();
        }

        // List files below
        if (strcmp(path, oldpath) != 0) {
            first_file_index = FILEENTRY_SIZE;
            if (!strncmp(path, "hdd0:/", 6)) {
                if (!strcmp(path, "hdd0:/")) { // hdd0: selected so list partitions
                    n = listpartitions(FileEntry);
                }
                else if (strcmp(path, "hdd0:/") > 0) { // hdd0:/partition, get partition name and mount
                    if ((part_num = mountPartition(path)) != -1) {
                        sprintf(path, "pfs%d:/", part_num); // Path becomes pfs0:/
                        n = listpfs(path, FileEntry, files_too);
                        //n = listdir(path, FileEntry, files_too);
                    }
                    else
                        n = 0;
                }
            }
            //else if (!strncmp(path, "pfs", 3)) {
                //n = listpfs(path, FileEntry, files_too);
            //}
            else {
                n = listpfs(path, FileEntry, files_too);
                //n = listdir(path, FileEntry, files_too); // n == max number of items + empty entry
            }
            if (n == 0) {
                path[0] = 0;
                strcpy(path, "path");
                n = listpfs(path, FileEntry, files_too);
                //n = listdir(path, FileEntry, files_too);
            }
            strcpy(oldpath, path); // Needed so listdir isn't called every loop
            search_query[0] = '\0';
            rebuild_search_filter(FileEntry, n, first_file_index, search_query,
                                  vis_idx, &vis_n, &vis_first_file);
            oldselect = -1; // So the screen draws on load
            printf("n = %d\n", n);
        }

        if (menu_id == 0 && search_open_req) {
            search_open_req = 0;
            search_clear_req = 0;
            run_search_keyboard(FileEntry, n, search_query, sizeof(search_query));
            rebuild_search_filter(FileEntry, n, first_file_index, search_query,
                                  vis_idx, &vis_n, &vis_first_file);
            selection = 0;
            oldselect = -1;
        }
        else if (menu_id == 0 && search_clear_req) {
            search_clear_req = 0;
            if (search_query[0] != '\0') {
                search_query[0] = '\0';
                rebuild_search_filter(FileEntry, n, first_file_index, search_query,
                                      vis_idx, &vis_n, &vis_first_file);
                selection = 0;
                oldselect = -1;
            }
        }
        else {
            search_open_req = 0;
            search_clear_req = 0;
        }

        /* Leave room for the search status bar when filtering */
        {
            int eff_max = (menu_id == 0 && search_query[0] != '\0' && max_item > 2)
                              ? (max_item - 1) : max_item;

            // Display list
            if (vis_n == 0) {
                selection = 0;
            }
            else {
                if (selection > (vis_n - 1)) { selection = 0; }
                if (selection < 0) { selection = (vis_n - 1); }
            }

            if (selection != oldselect) {
                art_cancel_debounce();
                art_fetch_req = 0;
                art_has_cached = 0;
                art_stem[0] = '\0';
                art_cached_path[0] = '\0';

                if (menu_id == 0) {
                    if (vis_n > 0 && selection >= 0 && selection < vis_n) {
                        int real_sel = vis_idx[selection];
                        if (!FileEntry[real_sel].dircheck && PS2Art_IsRomFile(FileEntry[real_sel].filename)) {
                            PS2Art_GetRomStem(FileEntry[real_sel].filename, art_stem, sizeof(art_stem));
                            if (PS2Art_FindCached(Settings.savepath, path, art_stem, art_cached_path, sizeof(art_cached_path))) {
                                if (PS2Art_LoadImageFile(gsGlobal, art_cached_path)) {
                                    art_has_cached = 1;
                                    strcpy(art_status, "Cached");
                                }
                                else {
                                    PS2Art_ClearImage();
                                    strcpy(art_status, "Bad Art File");
                                }
                            }
                            else {
                                PS2Art_ClearImage();
                                if (Settings.art_autofetch) {
                                    strcpy(art_status, "No Art");
                                    art_arm_debounce();
                                }
                                else {
                                    strcpy(art_status, "Auto Off");
                                }
                            }
                        }
                        else {
                            PS2Art_ClearImage();
                            strcpy(art_status, FileEntry[real_sel].dircheck ? "Folder" : "");
                        }
                    }
                    else {
                        PS2Art_ClearImage();
                        strcpy(art_status, "No Match");
                    }
                }

                draw_browser_frame(FileEntry, vis_idx, vis_n, vis_first_file,
                                   selection, eff_max, menu_id,
                                   menu_x1, menu_y1, menu_x2, menu_y2, text_line,
                                   &list_offset, art_status, search_query);
                art_needs_redraw = 0;
            }
            else if (menu_id == 0 && drawn_screen >= 2 && art_stem[0]) {
                int do_fetch = 0;
                int force_retry = 0;

                if (art_fetch_req) {
                    art_fetch_req = 0;
                    art_cancel_debounce();
                    do_fetch = 1;
                    force_retry = 1;
                }
                else if (g_art_alarm_fired && Settings.art_autofetch && !art_has_cached) {
                    g_art_alarm_fired = 0;
                    do_fetch = 1;
                    force_retry = 0;
                }

                if (do_fetch) {
                    char fetched_path[1280];
                    strcpy(art_status, "Fetching...");
                    draw_browser_frame(FileEntry, vis_idx, vis_n, vis_first_file,
                                       selection, eff_max, menu_id,
                                       menu_x1, menu_y1, menu_x2, menu_y2, text_line,
                                       &list_offset, art_status, search_query);

                    if (PS2NetArt_FetchArt(art_stem, Settings.savepath,
                                           fetched_path, sizeof(fetched_path),
                                           art_status, sizeof(art_status),
                                           force_retry)) {
                        if (PS2Art_LoadImageFile(gsGlobal, fetched_path)) {
                            art_has_cached = 1;
                        }
                        else {
                            PS2Art_ClearImage();
                            strcpy(art_status, "Decode Err");
                        }
                    }
                    art_needs_redraw = 1;
                }

                if (art_needs_redraw) {
                    draw_browser_frame(FileEntry, vis_idx, vis_n, vis_first_file,
                                       selection, eff_max, menu_id,
                                       menu_x1, menu_y1, menu_x2, menu_y2, text_line,
                                       &list_offset, art_status, search_query);
                    art_needs_redraw = 0;
                }
            }
            else {
                art_fetch_req = 0;
            }
        }

        // Post list directory options
        drawn_screen++;
        if (drawn_screen > 2) {
            drawn_screen = 2;
        }

        if (oldselect == -2) { // Clean up my memory usage and exit to elf
            art_cancel_debounce();
            PS2NetArt_Shutdown();
            free(vis_idx);
            free(FileEntry);
            RunLoaderElf(Settings.elfpath, ""); // Modify function to support hdd0:/partition/etc. paths
        }

        oldselect = selection;

        if (selected) {
            if (vis_n == 0 || selection < 0 || selection >= vis_n) {
                selected = 0;
            }
            else {
                int real_sel = vis_idx[selection];
                if (!strcmp(FileEntry[real_sel].filename, "..")) {
                    // If path is in partition root AND current partition number is not needed
                    if (!strcmp(path, "pfs0:/") || !strcmp(path, "pfs1:/") || !strcmp(path, "pfs2:/")) {
                        if (part_num != needed_path[0] || needed_path[1]) {
                            unmountPartition(part_num);
                            mpartitions[part_num][0] = 0;
                            strcpy(path, "hdd0:/");
                        }
                        else {
                            strcpy(path, "hdd0:/");
                        }
                    }
                    else {
                        strcpy(path, browseup(path));
                    }
                    if (h != 0)
                        h = h - 1;
                    selection = history[h];
                    oldselect = selection + 1;
                    selected = 0;
                }
                else if (FileEntry[real_sel].dircheck) { // If directory
                    if (strchr(path, '/') == NULL) { // "path" is the value
                        strcpy(path, FileEntry[real_sel].filename); // Copy device:/ to path
                        history[h] = real_sel;
                        h = h + 1;
                        selection = 0;
                        selected = 0;
                    }
                    else {
                        sprintf(path, "%s%s/", path, FileEntry[real_sel].filename);
                        history[h] = real_sel;
                        h = h + 1;
                        selection = 0;
                        printf("path is %s\n", path);
                        selected = 0;
                    }
                }
                else if (!FileEntry[real_sel].dircheck) { // If file
                    first_file_index = FILEENTRY_SIZE;
                    sprintf(path, "%s%s", path, FileEntry[real_sel].filename);
                    printf("rompath = %s\n", path);
                    history[h] = real_sel;
                    selected = 0;
                    free(vis_idx);
                    free(FileEntry);
                    if (!strncmp(path, "pfs", 3) && menu_id)
                        needed_path[0] = part_num; // part_num is -1 if not having browsed hdd
                    art_cancel_debounce();
                    return (char *)path;
                }
            }
        } // End if file selected
        if (selected_dir) {
            if (!strncmp(path, "pfs", 3) && menu_id)
                needed_path[1] = part_num;
            if (strcmp(path, "hdd0:/")) {
                free(vis_idx);
                free(FileEntry);
                art_cancel_debounce();
                return (char *)path;
            }
        }
    } // End list loop
}
