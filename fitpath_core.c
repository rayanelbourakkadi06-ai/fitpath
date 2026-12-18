/*
 * fitpath_core.c - the calculation and validation logic of fitpath.
 *
 * Split into three parts:
 *   1. formulas and lookup tables
 *   2. parsing "key=value" words into a profile
 *   3. the week-by-week projection loop
 */
#include "fitpath_core.h"

#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Below this difference two weights count as equal. Half a decagram is
 * far smaller than any bathroom scale can show. */
#define FIT_SAME_WEIGHT_KG 0.005

/* Floating-point sums are rarely exact, so "change >= remaining" gets a
 * tiny tolerance. Without it the loop could run one extra week to cover
 * 0.0000000001 kg. */
#define FIT_EPSILON 1e-9

/* ------------------------------------------------------------------ */
/* 1. Formulas and lookup tables                                       */
/* ------------------------------------------------------------------ */

double fit_bmr(enum fit_sex sex, double weight_kg, double height_cm, int age)
{
    /* Mifflin-St Jeor (1990). Chosen because it is the formula most
     * dietitians use today; the sex term is its only branch. */
    double shared = 10.0 * weight_kg + 6.25 * height_cm - 5.0 * age;
    return sex == FIT_MALE ? shared + 5.0 : shared - 161.0;
}

double fit_activity_factor(enum fit_activity activity)
{
    switch (activity) {
    case FIT_SEDENTARY: return 1.2;
    case FIT_LIGHT:     return 1.375;
    case FIT_MODERATE:  return 1.55;
    case FIT_ACTIVE:    return 1.725;
    }
    return 1.2; /* unreachable with a valid enum; lowest is the safe guess */
}

double fit_pace_kg(enum fit_pace pace)
{
    /* Fixed kilograms instead of a percentage: easier for a user to
     * picture "half a kilo a week" than "0.6 % of body weight". */
    switch (pace) {
    case FIT_SLOW:   return 0.25;
    case FIT_NORMAL: return 0.5;
    case FIT_FAST:   return 0.75;
    }
    return 0.25;
}

/* ------------------------------------------------------------------ */
/* 2. Parsing                                                          */
/* ------------------------------------------------------------------ */

enum fit_key { K_SEX, K_AGE, K_HEIGHT, K_WEIGHT, K_GOAL, K_ACTIVITY, K_PACE,
              K_COUNT };

static const char *const KEY_NAMES[K_COUNT] = {
    "sex", "age", "height", "weight", "goal", "activity", "pace"
};

/* The order of these words must match the enums in the header, because
 * the position found here is used directly as the enum value. */
static const char *const SEX_WORDS[]      = { "m", "f" };
static const char *const ACTIVITY_WORDS[] = { "sedentary", "light",
                                              "moderate", "active" };
static const char *const PACE_WORDS[]     = { "slow", "normal", "fast" };

#define COUNT_OF(list) ((int)(sizeof(list) / sizeof((list)[0])))

/* printf-style, so callers write normal format strings. The attribute
 * lets the compiler check those format strings like real printf calls. */
__attribute__((format(printf, 3, 4)))
static void explain(char *why, size_t why_size, const char *format, ...)
{
    if (why == NULL || why_size == 0)
        return;
    va_list args;
    va_start(args, format);
    vsnprintf(why, why_size, format, args);
    va_end(args);
}

static int find_word(const char *text, const char *const words[], int n)
{
    for (int i = 0; i < n; i++)
        if (strcmp(text, words[i]) == 0)
            return i;
    return -1;
}

/*
 * strtod alone is too forgiving: it accepts " 12", "0x1A" and "inf".
 * So we first allow only digits and at most one dot. A minus sign is
 * not allowed either, since no fitpath value can be negative.
 */
static int looks_like_number(const char *text)
{
    int digits = 0, dots = 0;
    for (const char *c = text; *c != '\0'; c++) {
        if (*c >= '0' && *c <= '9')
            digits++;
        else if (*c == '.')
            dots++;
        else
            return 0;
    }
    return digits > 0 && dots <= 1;
}

static enum fit_status read_number(const char *key, const char *text,
                                   double low, double high, int whole,
                                   double *out, char *why, size_t why_size)
{
    if (!looks_like_number(text)) {
        explain(why, why_size, "%s: '%s' is not a number", key, text);
        return FIT_ERR_NOT_NUMBER;
    }
    double value = strtod(text, NULL);
    if (whole && value != floor(value)) {
        explain(why, why_size, "%s: '%s' must be a whole number", key, text);
        return FIT_ERR_NOT_NUMBER;
    }
    if (value < low || value > high) {
        explain(why, why_size, "%s must be between %g and %g", key, low, high);
        return FIT_ERR_OUT_OF_RANGE;
    }
    *out = value;
    return FIT_OK;
}

static enum fit_status read_word(const char *key, const char *text,
                                 const char *const words[], int n,
                                 int *out, char *why, size_t why_size)
{
    int index = find_word(text, words, n);
    if (index < 0) {
        explain(why, why_size, "%s: unknown value '%s'", key, text);
        return FIT_ERR_UNKNOWN_WORD;
    }
    *out = index;
    return FIT_OK;
}

enum fit_status fit_parse_args(int count, char *const words[],
                               struct fit_profile *out,
                               char *why, size_t why_size)
{
    int seen[K_COUNT] = { 0 };
    double age = 0;
    int choice = 0;
    enum fit_status status = FIT_OK;

    for (int i = 0; i < count; i++) {
        const char *word = words[i];
        const char *equals = strchr(word, '=');

        if (equals == NULL || equals == word) {
            explain(why, why_size, "'%s' is not in key=value form", word);
            return FIT_ERR_BAD_FORMAT;
        }

        /* Compare only the part before '=' against the known keys. */
        size_t key_length = (size_t)(equals - word);
        int key = -1;
        for (int k = 0; k < K_COUNT; k++)
            if (strlen(KEY_NAMES[k]) == key_length &&
                strncmp(word, KEY_NAMES[k], key_length) == 0)
                key = k;

        if (key < 0) {
            explain(why, why_size, "unknown key in '%s'", word);
            return FIT_ERR_UNKNOWN_KEY;
        }
        if (seen[key]) {
            /* Rejecting repeats is safer than silently keeping the last
             * one: the user clearly meant something, but we can't tell what. */
            explain(why, why_size, "key '%s' given twice", KEY_NAMES[key]);
            return FIT_ERR_DUPLICATE_KEY;
        }
        seen[key] = 1;

        const char *value = equals + 1;
        const char *name = KEY_NAMES[key];
        switch (key) {
        case K_SEX:
            status = read_word(name, value, SEX_WORDS, COUNT_OF(SEX_WORDS),
                               &choice, why, why_size);
            out->sex = (enum fit_sex)choice;
            break;
        case K_AGE:
            status = read_number(name, value, 16, 100, 1, &age, why, why_size);
            out->age = (int)age;
            break;
        case K_HEIGHT:
            status = read_number(name, value, 120, 230, 0, &out->height_cm,
                                 why, why_size);
            break;
        case K_WEIGHT:
            status = read_number(name, value, 35, 300, 0, &out->weight_kg,
                                 why, why_size);
            break;
        case K_GOAL:
            status = read_number(name, value, 35, 300, 0, &out->goal_kg,
                                 why, why_size);
            break;
        case K_ACTIVITY:
            status = read_word(name, value, ACTIVITY_WORDS,
                               COUNT_OF(ACTIVITY_WORDS), &choice, why, why_size);
            out->activity = (enum fit_activity)choice;
            break;
        case K_PACE:
            status = read_word(name, value, PACE_WORDS, COUNT_OF(PACE_WORDS),
                               &choice, why, why_size);
            out->pace = (enum fit_pace)choice;
            break;
        }
        if (status != FIT_OK)
            return status;
    }

    /* Checked last, so that a typo like "hieght=180" is reported as an
     * unknown key (the real mistake) rather than as "height missing". */
    for (int k = 0; k < K_COUNT; k++) {
        if (!seen[k]) {
            explain(why, why_size, "missing key '%s'", KEY_NAMES[k]);
            return FIT_ERR_MISSING_KEY;
        }
    }
    return FIT_OK;
}

/* ------------------------------------------------------------------ */
/* 3. Projection                                                       */
/* ------------------------------------------------------------------ */

enum fit_status fit_project(const struct fit_profile *profile,
                            struct fit_plan *plan)
{
    memset(plan, 0, sizeof *plan);

    double gap = profile->goal_kg - profile->weight_kg;
    if (fabs(gap) < FIT_SAME_WEIGHT_KG)
        return FIT_ERR_SAME_WEIGHT;

    /* -1 = cut (lose weight), +1 = bulk (gain weight). Multiplying by
     * this lets one loop handle both directions. */
    int direction = gap < 0 ? -1 : 1;
    double factor = fit_activity_factor(profile->activity);
    double planned_kg = fit_pace_kg(profile->pace);
    double weight = profile->weight_kg;

    for (int n = 1; n <= FIT_MAX_WEEKS; n++) {
        /* Recalculated every week: a lighter body burns less, which is
         * why real diets slow down over time. Age is kept fixed because
         * it changes BMR by only 5 kcal per year. */
        double bmr = fit_bmr(profile->sex, weight, profile->height_cm,
                             profile->age);
        double burn = bmr * factor;
        double change = planned_kg;
        double target = burn + direction * change * FIT_KCAL_PER_KG / 7.0;
        int floor_hit = 0;

        /* Safety floor only matters on a cut: eating more is never unsafe
         * in the same way. When the floor wins, the deficit shrinks and
         * so does the weekly loss. */
        if (direction < 0) {
            double floor_kcal = bmr * FIT_FLOOR_RATIO;
            if (target < floor_kcal) {
                target = floor_kcal;
                change = (burn - floor_kcal) * 7.0 / FIT_KCAL_PER_KG;
                floor_hit = 1;
            }
        }

        /* Last week: only go as far as the goal, never past it. */
        double remaining = fabs(profile->goal_kg - weight);
        if (change >= remaining - FIT_EPSILON) {
            change = remaining;
            target = burn + direction * change * FIT_KCAL_PER_KG / 7.0;
            floor_hit = 0; /* the smaller step is above the floor anyway */
            plan->reached = 1;
        }

        weight = plan->reached ? profile->goal_kg : weight + direction * change;

        struct fit_week *row = &plan->weeks[plan->count++];
        row->number      = n;
        row->weight_kg   = weight;
        row->bmr         = bmr;
        row->burn        = burn;
        row->target_kcal = target;
        row->change_kg   = direction * change;
        row->floor_hit   = floor_hit;

        if (plan->reached)
            return FIT_OK;
    }
    return FIT_GOAL_NOT_REACHED;
}
