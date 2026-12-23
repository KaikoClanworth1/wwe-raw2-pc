/* The report zip (docs/logs.md). Plain C and Windows calls only, nothing of
 * the game: the launcher links raw2_reportzip.c too.
 *
 * Makes <game folder>\Logs\reports\RAW2 report <yyyymmdd-hhmmss>.zip from what
 * is in Logs\, the settings, a description of the PC and a list of the
 * installed files. The player's Windows name is taken out of every path.
 * `category`: one or two words ("Crash", "Graphics"); `details`: the player's
 * words. Returns 1 and the zip's path. */
#ifndef RAW2_REPORTZIP_H
#define RAW2_REPORTZIP_H
#ifdef __cplusplus
extern "C" {
#endif
int raw2_reportzip_make(const char *game_folder, const char *category, const char *details, char *zip_path, int n);
/* The same without pictures and memory dumps, for raw2_ports.c, which deletes it after sending. */
int raw2_reportzip_make_to_send(const char *game_folder, const char *category, const char *details, char *zip_path, int n);
#ifdef __cplusplus
}
#endif
#endif
