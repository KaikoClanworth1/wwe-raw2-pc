/* raw2_options - every PC option there is, in one table (Menu area): what it is called, what it does, what it can
 * be. The in-game pages are made from it; the launcher and anything else that lists options uses it too. A new
 * option is one line in raw2_options.c. The values themselves live in raw2_settings. Plain C, no game needed. */
#ifndef RAW2_OPTIONS_H
#define RAW2_OPTIONS_H
#ifdef __cplusplus
extern "C" {
#endif

typedef struct raw2_choice { int value; const char *text; } raw2_choice;
enum { RAW2_PAGE_GRAPHICS, RAW2_PAGE_OVERLAY, RAW2_PAGE_OPTIONS_COUNT,      /* pages made of options alone */
       RAW2_PAGE_CONTROLS = RAW2_PAGE_OPTIONS_COUNT };                       /* more lines on the CONTROLS page */
enum { RAW2_OPT_CHOICE, RAW2_OPT_SLIDER, RAW2_OPT_RESOLUTION };

typedef struct raw2_option {
    int page, kind;
    const char *section, *key;
    const char *label;              /* as the menu shows it: capitals */
    const char *help;               /* one sentence for the line at the bottom */
    int def;
    const raw2_choice *choice;      /* RAW2_OPT_CHOICE */
    int choices, min, max;          /* RAW2_OPT_SLIDER: min..max */
} raw2_option;

const raw2_option *raw2_options(int *count);
/* the n-th option of a page, NULL past the last */
const raw2_option *raw2_option_at(int page, int n);

/* What it can be set to: the number of choices, and the text of each. (The resolutions are the screen's own.) */
int         raw2_option_choices(const raw2_option *o);
const char *raw2_option_choice_text(const raw2_option *o, int i);
/* The choice set now (nearest, if the file holds a value that is not in the list), and setting one. */
int         raw2_option_index(const raw2_option *o);
void        raw2_option_set_index(const raw2_option *o, int i);
/* Sliders. */
int         raw2_option_value(const raw2_option *o);
void        raw2_option_set_value(const raw2_option *o, int v);
/* The value as shown on the page. */
void        raw2_option_text(const raw2_option *o, char *out, int n);
/* A whole page back to how it came. */
void        raw2_options_defaults(int page);

#ifdef __cplusplus
}
#endif
#endif
