/*
 * fitpath_core.h - shared types and functions for the fitpath projector.
 *
 * The core never prints and never exits. It only turns text into a
 * profile and a profile into a week-by-week plan. That keeps it easy to
 * unit-test: the tests call these functions directly and look at the
 * returned values.
 */
#ifndef FITPATH_CORE_H
#define FITPATH_CORE_H

#include <stddef.h>

/* Model constants. Named here so the README and tests can point at them. */
#define FIT_MAX_WEEKS    52      /* one year, then we ask for a new goal  */
#define FIT_KCAL_PER_KG  7700.0  /* energy stored in 1 kg of body fat     */
#define FIT_FLOOR_RATIO  1.1     /* never eat below BMR x 1.1 on a cut    */

/*
 * Exit codes, grouped by tens so a test can tell what kind of problem
 * happened just from the first digit:
 *   1x = the command line itself is malformed
 *   2x = a value is wrong
 *   3x = the input is valid, but the projection has no normal answer
 */
enum fit_status {
    FIT_OK                = 0,
    FIT_ERR_MISSING_KEY   = 10,
    FIT_ERR_UNKNOWN_KEY   = 11,
    FIT_ERR_DUPLICATE_KEY = 12,
    FIT_ERR_BAD_FORMAT    = 13,
    FIT_ERR_NOT_NUMBER    = 20,
    FIT_ERR_OUT_OF_RANGE  = 21,
    FIT_ERR_UNKNOWN_WORD  = 22,
    FIT_ERR_SAME_WEIGHT   = 30,
    FIT_GOAL_NOT_REACHED  = 31
};

enum fit_sex      { FIT_MALE, FIT_FEMALE };
enum fit_activity { FIT_SEDENTARY, FIT_LIGHT, FIT_MODERATE, FIT_ACTIVE };
enum fit_pace     { FIT_SLOW, FIT_NORMAL, FIT_FAST };

struct fit_profile {
    enum fit_sex      sex;
    int               age;
    double            height_cm;
    double            weight_kg;
    double            goal_kg;
    enum fit_activity activity;
    enum fit_pace     pace;
};

/* One row of the output table. */
struct fit_week {
    int    number;
    double weight_kg;    /* weight at the END of this week          */
    double bmr;          /* resting burn at the START of this week  */
    double burn;         /* bmr x activity factor                   */
    double target_kcal;  /* what to eat per day this week           */
    double change_kg;    /* signed: negative = lost, positive = gained */
    int    floor_hit;    /* 1 if the safety floor slowed this week  */
};

struct fit_plan {
    struct fit_week weeks[FIT_MAX_WEEKS];
    int             count;     /* how many rows are filled         */
    int             reached;   /* 1 if the goal weight was reached */
};

/* Formulas and lookup tables. */
double fit_bmr(enum fit_sex sex, double weight_kg, double height_cm, int age);
double fit_activity_factor(enum fit_activity activity);
double fit_pace_kg(enum fit_pace pace);

/*
 * Turn command-line words like "age=25" into a profile.
 * On error, returns a non-zero fit_status and writes a short reason
 * into `why` (if why is not NULL).
 */
enum fit_status fit_parse_args(int count, char *const words[],
                               struct fit_profile *out,
                               char *why, size_t why_size);

/* Run the week-by-week projection. Returns FIT_OK, FIT_ERR_SAME_WEIGHT
 * or FIT_GOAL_NOT_REACHED. The plan is filled in either way. */
enum fit_status fit_project(const struct fit_profile *profile,
                            struct fit_plan *plan);

#endif
