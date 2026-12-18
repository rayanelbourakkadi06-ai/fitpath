/*
 * test_fitpath.c - tests for fitpath, grouped by kind:
 *   unit        one formula or rule at a time
 *   smoke       "does it run at all?"
 *   sanity      results move in the direction common sense expects
 *   regression  a full known projection, pinned row by row
 *   acceptance  promises made to the user, checked over many profiles
 *   security    hostile or edge-case input is refused safely
 *   performance a year-long projection stays fast
 *   validation  the input rules: which inputs are accepted, which refused
 *   integration parser + projection joined: text in, finished plan out
 *   system      the whole program (CLI + core) against the written rules
 *   end-to-end  a person's whole task, from typing the input to the answer
 *   ui          what the person sees: table header, columns, result line
 *   api         the CLI contract other programs rely on (exit codes, stderr)
 *   integration the real CLI code, called in-process (no ./fitpath needed)
 *
 * The core is linked in, and the CLI (fitpath.c) is #included with its
 * main renamed, so the program-level tests run the real CLI code.
 *
 * Each test returns NULL when it passes, or a short message saying what
 * went wrong. The runner counts results and exits with 1 if anything
 * failed, so `make`, Docker or CI can stop on a broken build.
 *
 * Expected numbers were worked out by hand from the formulas in the
 * spec (see README), not copied from the program's own output.
 */
/* pipe()/dup2()/read() are POSIX, not plain C11, so ask for them. */
#define _POSIX_C_SOURCE 200809L

#include "fitpath_core.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <time.h>

/* The CLI is compiled INTO this test file (its main renamed), so the
 * program-level tests run the real fitpath code without needing a
 * separate ./fitpath binary or a shell. Works the same standalone and
 * inside the Docker verify stage. */
#define main fitpath_cli_main
#include "fitpath.c"
#undef main

#define EXPECT(condition, message) \
    do { if (!(condition)) return (message); } while (0)

static int close_to(double actual, double expected, double tolerance)
{
    return fabs(actual - expected) <= tolerance;
}

static struct fit_profile person(enum fit_sex sex, int age, double height,
                                 double weight, double goal,
                                 enum fit_activity activity, enum fit_pace pace)
{
    struct fit_profile p = { sex, age, height, weight, goal, activity, pace };
    return p;
}

/* Split a line like "sex=m age=25" into words and parse them, so the
 * parsing tests read like real command lines. */
static enum fit_status parse_line(const char *line, struct fit_profile *out,
                                  char *why, size_t why_size)
{
    char buffer[256];
    char *words[16];
    int count = 0;

    snprintf(buffer, sizeof buffer, "%s", line);
    for (char *w = strtok(buffer, " "); w != NULL && count < 16;
         w = strtok(NULL, " "))
        words[count++] = w;

    return fit_parse_args(count, words, out, why, why_size);
}

#define FULL_LINE "sex=f age=31 height=168 weight=74.5 goal=66 " \
                  "activity=light pace=slow"

/* ---------------------------------------------------------------- */
/* Formulas                                                          */
/* ---------------------------------------------------------------- */

static const char *test_bmr_man(void)
{
    /* 10*80 + 6.25*180 - 5*30 + 5 = 800 + 1125 - 150 + 5 = 1780 */
    EXPECT(close_to(fit_bmr(FIT_MALE, 80, 180, 30), 1780.0, 1e-9),
           "man 80 kg / 180 cm / 30 y should be 1780 kcal");
    return NULL;
}

static const char *test_bmr_woman(void)
{
    /* 10*60 + 6.25*165 - 5*25 - 161 = 600 + 1031.25 - 125 - 161 */
    EXPECT(close_to(fit_bmr(FIT_FEMALE, 60, 165, 25), 1345.25, 1e-9),
           "woman 60 kg / 165 cm / 25 y should be 1345.25 kcal");
    return NULL;
}

static const char *test_lookup_tables(void)
{
    EXPECT(fit_activity_factor(FIT_SEDENTARY) == 1.2,   "sedentary != 1.2");
    EXPECT(fit_activity_factor(FIT_LIGHT)     == 1.375, "light != 1.375");
    EXPECT(fit_activity_factor(FIT_MODERATE)  == 1.55,  "moderate != 1.55");
    EXPECT(fit_activity_factor(FIT_ACTIVE)    == 1.725, "active != 1.725");
    EXPECT(fit_pace_kg(FIT_SLOW)   == 0.25, "slow != 0.25 kg");
    EXPECT(fit_pace_kg(FIT_NORMAL) == 0.5,  "normal != 0.5 kg");
    EXPECT(fit_pace_kg(FIT_FAST)   == 0.75, "fast != 0.75 kg");
    return NULL;
}

/* ---------------------------------------------------------------- */
/* Projection                                                        */
/* ---------------------------------------------------------------- */

static const char *test_cut_first_week(void)
{
    /* bmr 1905, burn 1905*1.55 = 2952.75, deficit 0.5*7700/7 = 550,
     * floor 2095.5 is below 2402.75 so it must not trigger. */
    struct fit_profile p = person(FIT_MALE, 25, 180, 90, 80,
                                  FIT_MODERATE, FIT_NORMAL);
    struct fit_plan plan;
    fit_project(&p, &plan);
    const struct fit_week *w = &plan.weeks[0];

    EXPECT(close_to(w->bmr, 1905.0, 1e-9),          "week 1 bmr should be 1905");
    EXPECT(close_to(w->burn, 2952.75, 1e-9),        "week 1 burn should be 2952.75");
    EXPECT(close_to(w->target_kcal, 2402.75, 1e-9), "week 1 target should be 2402.75");
    EXPECT(close_to(w->change_kg, -0.5, 1e-9),      "week 1 change should be -0.5 kg");
    EXPECT(close_to(w->weight_kg, 89.5, 1e-9),      "week 1 should end at 89.5 kg");
    EXPECT(!w->floor_hit,                           "floor should not trigger");
    return NULL;
}

static const char *test_floor_slows_small_sedentary_cut(void)
{
    /* bmr 1189, burn 1426.8, floor 1307.9. Fast pace wants 825 kcal
     * less (601.8) - far under the floor - so the floor wins and the
     * loss is only (1426.8 - 1307.9) * 7 / 7700 = 0.10809 kg. */
    struct fit_profile p = person(FIT_FEMALE, 30, 160, 50, 45,
                                  FIT_SEDENTARY, FIT_FAST);
    struct fit_plan plan;
    fit_project(&p, &plan);
    const struct fit_week *w = &plan.weeks[0];

    EXPECT(w->floor_hit,                            "floor should trigger");
    EXPECT(close_to(w->target_kcal, 1307.9, 1e-9),  "target should equal the floor 1307.9");
    EXPECT(close_to(w->change_kg, -0.10809, 1e-5),  "loss should shrink to ~0.108 kg");
    return NULL;
}

static const char *test_bulk_reaches_goal(void)
{
    /* +2 kg at 0.25 kg/week = exactly 8 weeks, eating above burn. */
    struct fit_profile p = person(FIT_MALE, 20, 175, 70, 72,
                                  FIT_ACTIVE, FIT_SLOW);
    struct fit_plan plan;
    enum fit_status status = fit_project(&p, &plan);

    EXPECT(status == FIT_OK,                      "bulk should reach the goal");
    EXPECT(plan.count == 8,                      "2 kg at 0.25 kg/week should take 8 weeks");
    EXPECT(plan.weeks[0].change_kg > 0,          "bulk weeks should gain weight");
    EXPECT(plan.weeks[0].target_kcal > plan.weeks[0].burn,
                                                 "bulk target should be above burn");
    EXPECT(close_to(plan.weeks[7].weight_kg, 72, 1e-9), "should end exactly at 72 kg");
    return NULL;
}

static const char *test_last_week_does_not_overshoot(void)
{
    /* Only 0.3 kg left but the pace is 0.5: the step must shrink. */
    struct fit_profile p = person(FIT_MALE, 25, 180, 80.3, 80,
                                  FIT_MODERATE, FIT_NORMAL);
    struct fit_plan plan;
    enum fit_status status = fit_project(&p, &plan);
    const struct fit_week *w = &plan.weeks[0];

    EXPECT(status == FIT_OK && plan.count == 1, "should finish in one week");
    EXPECT(close_to(w->change_kg, -0.3, 1e-9), "last step should be -0.3 kg, not -0.5");
    EXPECT(close_to(w->weight_kg, 80.0, 1e-9), "should stop exactly at 80 kg");
    EXPECT(close_to(w->target_kcal, w->burn - 330.0, 1e-9),
           "target should match the smaller 0.3 kg deficit (330 kcal)");
    return NULL;
}

static const char *test_year_limit_and_adaptation(void)
{
    /* A 40 kg goal for a sedentary person: the floor allows only about
     * 0.14 kg per week, so a year is nowhere near enough. */
    struct fit_profile p = person(FIT_FEMALE, 40, 160, 90, 50,
                                  FIT_SEDENTARY, FIT_SLOW);
    struct fit_plan plan;
    enum fit_status status = fit_project(&p, &plan);
    const struct fit_week *first = &plan.weeks[0];
    const struct fit_week *last = &plan.weeks[FIT_MAX_WEEKS - 1];

    EXPECT(status == FIT_GOAL_NOT_REACHED, "should report goal not reached");
    EXPECT(plan.count == FIT_MAX_WEEKS,     "should stop after exactly 52 weeks");
    EXPECT(!plan.reached,                  "reached flag should be 0");
    EXPECT(last->bmr < first->bmr,         "bmr should drop as weight drops");
    EXPECT(fabs(last->change_kg) < fabs(first->change_kg),
           "weekly loss should shrink over time (metabolic adaptation)");

    for (int i = 0; i < plan.count; i++)
        EXPECT(plan.weeks[i].target_kcal >= plan.weeks[i].bmr * FIT_FLOOR_RATIO - 1e-9,
               "no week may go below the safety floor");
    return NULL;
}

static const char *test_same_weight_rejected(void)
{
    struct fit_profile p = person(FIT_MALE, 40, 175, 77, 77,
                                  FIT_LIGHT, FIT_NORMAL);
    struct fit_plan plan;
    EXPECT(fit_project(&p, &plan) == FIT_ERR_SAME_WEIGHT,
           "goal == weight should give status 30");
    return NULL;
}

/* ---------------------------------------------------------------- */
/* Parsing                                                           */
/* ---------------------------------------------------------------- */

static const char *test_parse_any_order(void)
{
    struct fit_profile p;
    char why[160];
    EXPECT(parse_line("pace=slow goal=66 activity=light weight=74.5 "
                      "height=168 age=31 sex=f", &p, why, sizeof why) == FIT_OK,
           "shuffled keys should still parse");
    EXPECT(p.sex == FIT_FEMALE && p.age == 31,         "sex/age read wrong");
    EXPECT(p.height_cm == 168 && p.weight_kg == 74.5, "height/weight read wrong");
    EXPECT(p.goal_kg == 66,                           "goal read wrong");
    EXPECT(p.activity == FIT_LIGHT && p.pace == FIT_SLOW, "activity/pace read wrong");
    return NULL;
}

static const char *test_parse_shape_errors(void)
{
    struct fit_profile p;
    char why[160];

    EXPECT(parse_line("sex=f age=31 height=168 weight=74.5 goal=66 activity=light",
                      &p, why, sizeof why) == FIT_ERR_MISSING_KEY,
           "missing pace should give 10");
    EXPECT(strstr(why, "pace") != NULL, "error message should name the missing key");

    EXPECT(parse_line(FULL_LINE " hieght=168", &p, why, sizeof why)
           == FIT_ERR_UNKNOWN_KEY, "misspelt key should give 11");
    EXPECT(parse_line(FULL_LINE " age=40", &p, why, sizeof why)
           == FIT_ERR_DUPLICATE_KEY, "repeated key should give 12");
    EXPECT(parse_line("age31", &p, why, sizeof why)
           == FIT_ERR_BAD_FORMAT, "word without '=' should give 13");
    EXPECT(parse_line("=31", &p, why, sizeof why)
           == FIT_ERR_BAD_FORMAT, "empty key should give 13");
    return NULL;
}

static const char *test_parse_bad_numbers(void)
{
    struct fit_profile p;
    char why[160];

    EXPECT(parse_line("age=abc", &p, why, sizeof why) == FIT_ERR_NOT_NUMBER,
           "letters should give 20");
    EXPECT(parse_line("weight=80kg", &p, why, sizeof why) == FIT_ERR_NOT_NUMBER,
           "unit suffix should give 20");
    EXPECT(parse_line("weight=-80", &p, why, sizeof why) == FIT_ERR_NOT_NUMBER,
           "minus sign should give 20");
    EXPECT(parse_line("age=31.5", &p, why, sizeof why) == FIT_ERR_NOT_NUMBER,
           "fractional age should give 20");
    EXPECT(parse_line("height=", &p, why, sizeof why) == FIT_ERR_NOT_NUMBER,
           "empty value should give 20");
    return NULL;
}

static const char *test_parse_ranges(void)
{
    struct fit_profile p;
    char why[160];

    EXPECT(parse_line("age=15", &p, why, sizeof why) == FIT_ERR_OUT_OF_RANGE,
           "age 15 is below 16 and should give 21");
    EXPECT(parse_line("goal=300.1", &p, why, sizeof why) == FIT_ERR_OUT_OF_RANGE,
           "goal 300.1 is above 300 and should give 21");
    /* Edges are inclusive: 16 and 100 are allowed. Missing keys are
     * fine here because we only check that the range test passes. */
    EXPECT(parse_line("age=16", &p, why, sizeof why) == FIT_ERR_MISSING_KEY,
           "age 16 should be accepted");
    EXPECT(parse_line("age=100", &p, why, sizeof why) == FIT_ERR_MISSING_KEY,
           "age 100 should be accepted");
    return NULL;
}

static const char *test_parse_unknown_words(void)
{
    struct fit_profile p;
    char why[160];

    EXPECT(parse_line("activity=lazy", &p, why, sizeof why) == FIT_ERR_UNKNOWN_WORD,
           "activity=lazy should give 22");
    EXPECT(parse_line("pace=turbo", &p, why, sizeof why) == FIT_ERR_UNKNOWN_WORD,
           "pace=turbo should give 22");
    EXPECT(parse_line("sex=M", &p, why, sizeof why) == FIT_ERR_UNKNOWN_WORD,
           "words are lowercase only, so sex=M should give 22");
    return NULL;
}

/* ---------------------------------------------------------------- */
/* smoke                                                            */

static const char *test_smoke_projection_runs(void)
{
    struct fit_profile p = person(FIT_MALE, 25, 180, 90, 85, FIT_MODERATE, FIT_NORMAL);
    struct fit_plan plan;
    EXPECT(fit_project(&p, &plan) == FIT_OK, "a plain cut should return FIT_OK");
    EXPECT(plan.count > 0 && plan.reached == 1, "plan should have rows and reach the goal");
    return NULL;
}

/* ---------------------------------------------------------------- */
/* sanity                                                           */

static const char *test_sanity_directions(void)
{
    /* heavier -> higher BMR; older -> lower; woman = man - 166 */
    EXPECT(fit_bmr(FIT_MALE, 91, 180, 25) > fit_bmr(FIT_MALE, 90, 180, 25),
           "more weight should mean a higher BMR");
    EXPECT(fit_bmr(FIT_MALE, 90, 180, 50) < fit_bmr(FIT_MALE, 90, 180, 25),
           "an older person should have a lower BMR");
    EXPECT(close_to(fit_bmr(FIT_MALE, 70, 170, 30) - fit_bmr(FIT_FEMALE, 70, 170, 30),
                    166.0, 1e-9), "man and woman should differ by 5 - (-161) = 166");

    /* a faster pace can never take MORE weeks */
    struct fit_profile slow = person(FIT_FEMALE, 30, 170, 80, 74, FIT_ACTIVE, FIT_SLOW);
    struct fit_profile fast = slow;
    fast.pace = FIT_FAST;
    struct fit_plan a, b;
    fit_project(&slow, &a);
    fit_project(&fast, &b);
    EXPECT(b.count <= a.count, "pace=fast should not take longer than pace=slow");
    return NULL;
}

/* ---------------------------------------------------------------- */
/* regression: m 25 y 180 cm, 90 -> 85 kg, moderate, normal          */
/* The README shows this exact table; if the maths drifts, this fails. */

static const char *test_regression_reference_cut(void)
{
    struct fit_profile p = person(FIT_MALE, 25, 180, 90, 85, FIT_MODERATE, FIT_NORMAL);
    struct fit_plan plan;
    EXPECT(fit_project(&p, &plan) == FIT_OK, "reference cut should succeed");
    EXPECT(plan.count == 10, "reference cut should take exactly 10 weeks");
    for (int i = 0; i < plan.count; i++) {
        /* week n starts at 90 - 0.5*(n-1) kg; bmr = 10w + 1125 - 125 + 5 */
        double start = 90.0 - 0.5 * i;
        double bmr = 10.0 * start + 1005.0;
        EXPECT(close_to(plan.weeks[i].bmr, bmr, 1e-9), "a weekly BMR drifted");
        EXPECT(close_to(plan.weeks[i].change_kg, -0.5, 1e-9), "a weekly change drifted");
        EXPECT(plan.weeks[i].floor_hit == 0, "no week should hit the floor here");
    }
    /* week 10: bmr 1860, burn 2883, target 2883 - 550 = 2333 */
    EXPECT(close_to(plan.weeks[9].target_kcal, 2333.0, 1e-9), "week 10 target should be 2333");
    EXPECT(close_to(plan.weeks[9].weight_kg, 85.0, 1e-9), "week 10 should end at 85 kg");
    return NULL;
}

/* ---------------------------------------------------------------- */
/* acceptance: over many profiles, the user's promises hold          */

static const char *test_acceptance_promises(void)
{
    const double weights[] = { 50, 70, 95, 130 };
    const double goals[]   = { 48, 65, 100, 120 };
    int checked = 0;

    for (int s = 0; s < 2; s++)
    for (int a = 0; a < 4; a++)
    for (int pc = 0; pc < 3; pc++)
    for (int w = 0; w < 4; w++)
    for (int g = 0; g < 4; g++) {
        if (weights[w] == goals[g]) continue;
        struct fit_profile p = person((enum fit_sex)s, 35, 172, weights[w], goals[g],
                                      (enum fit_activity)a, (enum fit_pace)pc);
        struct fit_plan plan;
        enum fit_status st = fit_project(&p, &plan);
        EXPECT(st == FIT_OK || st == FIT_GOAL_NOT_REACHED, "valid profile gave an error");
        EXPECT(plan.count >= 1 && plan.count <= FIT_MAX_WEEKS, "plan length out of 1..52");

        int cut = goals[g] < weights[w];
        for (int i = 0; i < plan.count; i++) {
            const struct fit_week *wk = &plan.weeks[i];
            /* promise 1: a cut never asks you to eat below BMR x 1.1 */
            if (cut)
                EXPECT(wk->target_kcal >= wk->bmr * FIT_FLOOR_RATIO - 1e-6,
                       "a cut target went below the safety floor");
            /* promise 2: never move past the goal */
            EXPECT(cut ? wk->weight_kg >= goals[g] - 1e-9 : wk->weight_kg <= goals[g] + 1e-9,
                   "a week overshot the goal");
        }
        /* promise 3: when reached, the last row is exactly the goal */
        if (st == FIT_OK)
            EXPECT(close_to(plan.weeks[plan.count - 1].weight_kg, goals[g], 1e-9),
                   "last week should land exactly on the goal");
        checked++;
    }
    EXPECT(checked == 2 * 4 * 3 * 16, "not every profile was checked");
    return NULL;
}

/* ---------------------------------------------------------------- */
/* security / boundaries                                            */

static const char *test_security_hostile_input(void)
{
    struct fit_profile p;
    char why[128];
    /* shell characters are just an unknown word, never executed */
    EXPECT(parse_line("sex=m;rm age=25 height=180 weight=90 goal=85 activity=moderate pace=normal",
                      &p, why, sizeof why) == FIT_ERR_UNKNOWN_WORD, "sex=m;rm should give 22");
    /* exponent / hex / overflow tricks are not plain numbers */
    EXPECT(parse_line("sex=m age=25 height=180 weight=1e999 goal=85 activity=moderate pace=normal",
                      &p, why, sizeof why) == FIT_ERR_NOT_NUMBER, "1e999 should give 20");
    EXPECT(parse_line("sex=m age=25 height=180 weight=0x5A goal=85 activity=moderate pace=normal",
                      &p, why, sizeof why) == FIT_ERR_NOT_NUMBER, "0x5A should give 20");
    /* exact edges: 16 and 100 are allowed, 15 and 101 are not */
    EXPECT(parse_line("sex=m age=16 height=180 weight=90 goal=85 activity=moderate pace=normal",
                      &p, why, sizeof why) == FIT_OK, "age 16 should be accepted");
    EXPECT(parse_line("sex=m age=100 height=180 weight=90 goal=85 activity=moderate pace=normal",
                      &p, why, sizeof why) == FIT_OK, "age 100 should be accepted");
    EXPECT(parse_line("sex=m age=15 height=180 weight=90 goal=85 activity=moderate pace=normal",
                      &p, why, sizeof why) == FIT_ERR_OUT_OF_RANGE, "age 15 should give 21");
    EXPECT(parse_line("sex=m age=101 height=180 weight=90 goal=85 activity=moderate pace=normal",
                      &p, why, sizeof why) == FIT_ERR_OUT_OF_RANGE, "age 101 should give 21");
    /* the error text always fits the buffer, even a tiny one */
    char tiny[8];
    parse_line("sex=m age=25 height=180 weight=90 goal=85 activity=a-very-long-unknown-word pace=normal",
               &p, tiny, sizeof tiny);
    EXPECT(memchr(tiny, '\0', sizeof tiny) != NULL, "error text overflowed its buffer");
    return NULL;
}

/* ---------------------------------------------------------------- */
/* performance                                                      */

static const char *test_performance_many_projections(void)
{
    /* the slowest case: a full 52-week year. 1000 of them must take
     * well under a second, or the web server would feel sluggish. */
    struct fit_profile p = person(FIT_FEMALE, 40, 160, 90, 50, FIT_SEDENTARY, FIT_SLOW);
    struct fit_plan plan;
    clock_t start = clock();
    for (int i = 0; i < 1000; i++)
        fit_project(&p, &plan);
    double seconds = (double)(clock() - start) / CLOCKS_PER_SEC;
    EXPECT(plan.count == FIT_MAX_WEEKS, "the slow case should use all 52 weeks");
    EXPECT(seconds < 1.0, "1000 year-long projections took over 1 second");
    return NULL;
}

/* ---------------------------------------------------------------- */
/* Running the real CLI in-process                                   */

struct cli_run {
    int  code;        /* exit code returned by fitpath's main */
    char out[8192];   /* what it printed on stdout */
    char err[8192];   /* what it printed on stderr */
};

/* Reads a whole pipe into buf (truncated safely if too long). */
static void drain(int fd, char *buf, size_t size)
{
    size_t used = 0;
    char chunk[1024];
    ssize_t n;
    while ((n = read(fd, chunk, sizeof chunk)) > 0) {
        for (ssize_t i = 0; i < n && used + 1 < size; i++)
            buf[used++] = chunk[i];
    }
    buf[used] = '\0';
    close(fd);
}

/* Calls fitpath's own main() with args split on spaces, capturing
 * stdout and stderr through pipes. Output is small, so the pipes
 * never fill up before we read them. */
static void run_cli_full(const char *args, struct cli_run *r)
{
    char buffer[1024];
    char *argv[32];
    int argc = 0;

    argv[argc++] = "fitpath";
    snprintf(buffer, sizeof buffer, "%s", args);
    for (char *w = strtok(buffer, " "); w != NULL && argc < 31; w = strtok(NULL, " "))
        argv[argc++] = w;
    argv[argc] = NULL;

    int po[2], pe[2];
    fflush(stdout);
    fflush(stderr);
    if (pipe(po) != 0 || pipe(pe) != 0) { r->code = -1; return; }
    int saved_out = dup(STDOUT_FILENO);
    int saved_err = dup(STDERR_FILENO);
    dup2(po[1], STDOUT_FILENO);
    dup2(pe[1], STDERR_FILENO);
    close(po[1]);
    close(pe[1]);

    r->code = fitpath_cli_main(argc, argv);

    fflush(stdout);
    fflush(stderr);
    dup2(saved_out, STDOUT_FILENO);
    dup2(saved_err, STDERR_FILENO);
    close(saved_out);
    close(saved_err);
    drain(po[0], r->out, sizeof r->out);
    drain(pe[0], r->err, sizeof r->err);
}

/* Last non-empty line of a text (the "result:" line on success). */
static void last_line_of(const char *text, char *last, size_t size)
{
    last[0] = '\0';
    const char *p = text;
    while (*p != '\0') {
        const char *nl = strchr(p, '\n');
        size_t len = nl ? (size_t)(nl - p) : strlen(p);
        if (len > 0) {
            if (len >= size) len = size - 1;
            memcpy(last, p, len);
            last[len] = '\0';
        }
        if (nl == NULL) break;
        p = nl + 1;
    }
}

static int count_lines(const char *text)
{
    int n = 0;
    for (; *text != '\0'; text++)
        if (*text == '\n') n++;
    return n;
}

#define REF_CUT "sex=m age=25 height=180 weight=90 goal=85 activity=moderate pace=normal"

/* ---------------------------------------------------------------- */
/* integration (CLI): the real program code, called in-process       */

static const char *test_integration_cli(void)
{
    struct cli_run r;
    char last[256];

    run_cli_full(REF_CUT, &r);
    EXPECT(r.code == 0, "reference cut should exit 0");
    last_line_of(r.out, last, sizeof last);
    EXPECT(strcmp(last, "result: goal 85.0 kg reached in 10 weeks") == 0,
           "CLI result line is wrong");

    run_cli_full("sex=m age=25 height=180 weight=90 goal=85 activity=couch pace=normal", &r);
    EXPECT(r.code == 22, "activity=couch should exit 22");
    run_cli_full("sex=f age=40 height=160 weight=90 goal=50 activity=sedentary pace=slow", &r);
    EXPECT(r.code == 31, "unreachable goal should exit 31");
    run_cli_full("sex=m", &r);
    EXPECT(r.code == 10, "missing keys should exit 10");
    return NULL;
}

/* ---------------------------------------------------------------- */
/* integration (parser + projection): text in, finished plan out     */

static const char *test_integration_parse_then_project(void)
{
    struct fit_profile p;
    struct fit_plan plan;
    char why[128];

    /* keys in a shuffled order must give the same plan as the struct */
    EXPECT(parse_line("goal=85 pace=normal weight=90 sex=m activity=moderate height=180 age=25",
                      &p, why, sizeof why) == FIT_OK, "shuffled keys should parse");
    EXPECT(fit_project(&p, &plan) == FIT_OK, "parsed profile should project");
    EXPECT(plan.count == 10, "parsed reference cut should take 10 weeks");
    EXPECT(close_to(plan.weeks[9].weight_kg, 85.0, 1e-9), "parsed cut should end at 85 kg");

    /* the same numbers written as a struct give the same plan */
    struct fit_profile q = person(FIT_MALE, 25, 180, 90, 85, FIT_MODERATE, FIT_NORMAL);
    struct fit_plan plan2;
    fit_project(&q, &plan2);
    EXPECT(plan2.count == plan.count, "parsed and struct profiles disagree on weeks");
    for (int i = 0; i < plan.count; i++)
        EXPECT(close_to(plan.weeks[i].target_kcal, plan2.weeks[i].target_kcal, 1e-9),
               "parsed and struct profiles disagree on a target");

    /* a parse error must stop the pipeline: nothing is projected */
    EXPECT(parse_line("sex=m age=25 height=180 weight=90 goal=85 activity=moderate pace=warp",
                      &p, why, sizeof why) == FIT_ERR_UNKNOWN_WORD,
           "pace=warp should fail parsing before any projection");
    return NULL;
}

/* ---------------------------------------------------------------- */
/* system: the whole program against the rules written in the README */

static const char *test_system_requirements(void)
{
    struct cli_run r;

    /* R1: seven key=value inputs give a week-by-week table and a result */
    run_cli_full(REF_CUT, &r);
    EXPECT(r.code == 0 && strstr(r.out, "fitpath projection (cut 90.0 -> 85.0 kg)") != NULL,
           "R1: no projection header");
    EXPECT(strstr(r.out, "result: goal 85.0 kg reached") != NULL, "R1: no result line");

    /* R2: bad input is refused with an error on stderr and a non-zero code */
    run_cli_full("sex=m age=twelve height=180 weight=90 goal=85 activity=moderate pace=normal", &r);
    EXPECT(r.code == 20, "R2: age=twelve should exit 20");
    EXPECT(strncmp(r.err, "error: ", 7) == 0, "R2: error should go to stderr starting with 'error:'");
    EXPECT(r.out[0] == '\0', "R2: nothing should be printed on stdout for bad input");

    /* R3: a cut never asks to eat below BMR x 1.1 (floor marked F) */
    run_cli_full("sex=f age=30 height=160 weight=50 goal=49 activity=sedentary pace=fast", &r);
    EXPECT(r.code == 0 && strstr(r.out, "  F\n") != NULL, "R3: floor case should be marked F");

    /* R4: an unreachable goal stops after 52 weeks with exit 31 and a hint */
    run_cli_full("sex=f age=40 height=160 weight=90 goal=50 activity=sedentary pace=slow", &r);
    EXPECT(r.code == 31, "R4: unreachable goal should exit 31");
    EXPECT(strstr(r.out, "after 52 weeks") != NULL && strstr(r.out, "hint:") != NULL,
           "R4: 52-week stop should explain itself and give a hint");
    return NULL;
}

/* ---------------------------------------------------------------- */
/* end-to-end: a person's whole task, from typing input to the answer */

static const char *test_end_to_end_user_journey(void)
{
    struct cli_run r;

    /* person A wants to gain 2 kg slowly: 8 weeks, ends at 72.0 kg */
    run_cli_full("sex=m age=20 height=175 weight=70 goal=72 activity=active pace=slow", &r);
    EXPECT(r.code == 0, "bulk journey should exit 0");
    EXPECT(strstr(r.out, "fitpath projection (bulk 70.0 -> 72.0 kg)") != NULL,
           "bulk journey should say bulk");
    EXPECT(strstr(r.out, "result: goal 72.0 kg reached in 8 weeks") != NULL,
           "bulk journey should end with 8 weeks");

    /* person B mistypes, reads the error, fixes it, gets the answer */
    run_cli_full("sex=m age=25 height=180 weight=90 goal=85 activity=moderate pace=0.5", &r);
    EXPECT(r.code == 22 && strstr(r.err, "pace") != NULL, "mistyped pace should be explained");
    run_cli_full(REF_CUT, &r);
    EXPECT(r.code == 0 && strstr(r.out, "reached in 10 weeks") != NULL,
           "after fixing the input the answer should appear");

    /* person C is already at the goal: told there is nothing to project */
    run_cli_full("sex=m age=25 height=180 weight=90 goal=90 activity=moderate pace=normal", &r);
    EXPECT(r.code == 30 && strstr(r.err, "goal equals current weight") != NULL,
           "goal == weight should exit 30 with an explanation");
    return NULL;
}

/* ---------------------------------------------------------------- */
/* ui: what the person sees                                          */

static const char *test_ui_output_format(void)
{
    struct cli_run r;
    run_cli_full(REF_CUT, &r);
    EXPECT(r.code == 0, "reference cut should exit 0");
    EXPECT(strstr(r.out, "week   weight    bmr   burn  target  change  note") != NULL,
           "table header columns changed");
    EXPECT(strstr(r.out, "an estimate, not medical advice") != NULL,
           "disclaimer missing from the header");
    /* header line + column line + 10 week rows + result line = 13 lines */
    EXPECT(count_lines(r.out) == 13, "reference cut should print exactly 13 lines");
    EXPECT(strstr(r.out, "   1    89.50   1905   2953    2403   -0.50") != NULL,
           "week 1 row format changed");

    /* usage help is shown for shape errors (1x) */
    run_cli_full("sex=m", &r);
    EXPECT(strstr(r.err, "usage: fitpath sex=m|f") != NULL, "missing usage help for exit 10");
    return NULL;
}

/* ---------------------------------------------------------------- */
/* api: the CLI contract that server.py and scripts rely on          */

static const char *test_api_contract(void)
{
    struct { const char *args; int code; int on_stderr; } cases[] = {
        { REF_CUT, 0, 0 },
        { "age=25", 10, 1 },
        { "sex=m age=25 height=180 weight=90 goal=85 activity=moderate pace=normal colour=red", 11, 1 },
        { "sex=m sex=f age=25 height=180 weight=90 goal=85 activity=moderate pace=normal", 12, 1 },
        { "sex=m age25 height=180 weight=90 goal=85 activity=moderate pace=normal", 13, 1 },
        { "sex=m age=25 height=180 weight=abc goal=85 activity=moderate pace=normal", 20, 1 },
        { "sex=m age=25 height=180 weight=900 goal=85 activity=moderate pace=normal", 21, 1 },
        { "sex=x age=25 height=180 weight=90 goal=85 activity=moderate pace=normal", 22, 1 },
        { "sex=m age=25 height=180 weight=90 goal=90 activity=moderate pace=normal", 30, 1 },
        { "sex=f age=40 height=160 weight=90 goal=50 activity=sedentary pace=slow", 31, 0 },
    };
    struct cli_run r;
    for (size_t i = 0; i < sizeof cases / sizeof cases[0]; i++) {
        run_cli_full(cases[i].args, &r);
        EXPECT(r.code == cases[i].code, "an exit code of the CLI contract changed");
        if (cases[i].on_stderr)
            EXPECT(r.err[0] != '\0' && r.out[0] == '\0', "errors must go to stderr only");
        else
            EXPECT(r.err[0] == '\0' && r.out[0] != '\0', "results (0 and 31) must go to stdout only");
    }
    return NULL;
}

/* ---------------------------------------------------------------- */
/* validation: the input rules                                       */

static const char *test_validation_input_rules(void)
{
    struct fit_profile p;
    char why[128];
    struct { const char *line; enum fit_status want; } rules[] = {
        { FULL_LINE, FIT_OK },
        { "sex=f age=31 height=168 weight=74.5 goal=66 activity=light", FIT_ERR_MISSING_KEY },
        { "sex=f age=31 height=168 weight=74.5 goal=66 activity=light pace=slow pace2=x", FIT_ERR_UNKNOWN_KEY },
        { "sex=f age=31 height=168 weight=74.5 goal=66 activity=light pace=slow goal=67", FIT_ERR_DUPLICATE_KEY },
        { "sex=f age=31 height=168 weight=74.5 goal=66 activity=light pace", FIT_ERR_BAD_FORMAT },
        { "sex=f age=31 height=168 weight=74,5 goal=66 activity=light pace=slow", FIT_ERR_NOT_NUMBER },
        { "sex=f age=31 height=168 weight=20 goal=66 activity=light pace=slow", FIT_ERR_OUT_OF_RANGE },
        { "sex=f age=31 height=168 weight=74.5 goal=66 activity=Light pace=slow", FIT_ERR_UNKNOWN_WORD },
    };
    for (size_t i = 0; i < sizeof rules / sizeof rules[0]; i++)
        EXPECT(parse_line(rules[i].line, &p, why, sizeof why) == rules[i].want,
               "an input rule is not enforced as documented");

    /* goal == weight is valid input but has no projection (30) */
    EXPECT(parse_line("sex=m age=25 height=180 weight=90 goal=90 activity=moderate pace=normal",
                      &p, why, sizeof why) == FIT_OK, "goal == weight should parse");
    struct fit_plan plan;
    EXPECT(fit_project(&p, &plan) == FIT_ERR_SAME_WEIGHT, "goal == weight should give 30");

    /* every error must come with a reason */
    why[0] = '\0';
    parse_line("sex=f", &p, why, sizeof why);
    EXPECT(why[0] != '\0', "an error without a reason");
    return NULL;
}

/* ---------------------------------------------------------------- */
/* security: oversized input                                         */

static const char *test_security_oversized_input(void)
{
    struct cli_run r;
    char big[600];

    /* a 500-digit weight must be refused, not overflow or crash */
    strcpy(big, "sex=m age=25 height=180 weight=");
    memset(big + strlen(big), '9', 500);
    big[strlen("sex=m age=25 height=180 weight=") + 500] = '\0';
    strcat(big, " goal=85 activity=moderate pace=normal");
    run_cli_full(big, &r);
    EXPECT(r.code == 20 || r.code == 21, "a 500-digit weight should be refused (20 or 21)");

    /* NaN / Inf spellings are not plain numbers */
    run_cli_full("sex=m age=25 height=180 weight=nan goal=85 activity=moderate pace=normal", &r);
    EXPECT(r.code == 20, "weight=nan should exit 20");
    run_cli_full("sex=m age=25 height=180 weight=inf goal=85 activity=moderate pace=normal", &r);
    EXPECT(r.code == 20, "weight=inf should exit 20");

    /* shell syntax inside one argument is data, never a command */
    run_cli_full("sex=m age=25 height=180 weight=90 goal=85 activity=$(id) pace=normal", &r);
    EXPECT(r.code == 22, "activity=$(id) should exit 22");
    run_cli_full("sex=m age=25 height=180 weight=90 goal=85 activity=moderate pace=normal;id", &r);
    EXPECT(r.code == 22, "pace=normal;id should exit 22");
    return NULL;
}

/* ---------------------------------------------------------------- */

struct named_test {
    const char *name;
    const char *(*run)(void);
};

static const struct named_test TESTS[] = {
    { "unit: bmr for a man",                test_bmr_man },
    { "unit: bmr for a woman",               test_bmr_woman },
    { "unit: activity and pace tables",      test_lookup_tables },
    { "unit: cut: first week numbers",       test_cut_first_week },
    { "unit: cut: safety floor slows the loss",test_floor_slows_small_sedentary_cut },
    { "unit: bulk: reaches goal in 8 weeks", test_bulk_reaches_goal },
    { "unit: last week stops at the goal",   test_last_week_does_not_overshoot },
    { "unit: 52-week limit + bmr adaptation",test_year_limit_and_adaptation },
    { "unit: goal equal to weight is rejected",test_same_weight_rejected },
    { "unit: parse: keys in any order",      test_parse_any_order },
    { "unit: parse: missing/unknown/dup/format",test_parse_shape_errors },
    { "unit: parse: values that aren't numbers",test_parse_bad_numbers },
    { "unit: parse: range limits",           test_parse_ranges },
    { "unit: parse: unknown words",          test_parse_unknown_words },
    { "smoke: a projection runs",          test_smoke_projection_runs },
    { "sanity: results move the right way", test_sanity_directions },
    { "regression: reference 10-week cut", test_regression_reference_cut },
    { "acceptance: floor, goal, no overshoot (384 profiles)", test_acceptance_promises },
    { "security: hostile input and edges", test_security_hostile_input },
    { "performance: 1000 year-long runs < 1 s", test_performance_many_projections },
    { "validation: input rules accepted/refused", test_validation_input_rules },
    { "integration: parser + projection pipeline", test_integration_parse_then_project },
    { "integration: CLI called in-process",  test_integration_cli },
    { "system: whole program meets R1-R4",  test_system_requirements },
    { "end-to-end: user journeys incl. fix and retry", test_end_to_end_user_journey },
    { "ui: table header, rows, usage help", test_ui_output_format },
    { "api: exit-code and stdout/stderr contract", test_api_contract },
    { "security: oversized, nan/inf, shell syntax", test_security_oversized_input },
};

int main(void)
{
    int total = (int)(sizeof TESTS / sizeof TESTS[0]);
    int failed = 0;

    for (int i = 0; i < total; i++) {
        const char *problem = TESTS[i].run();
        if (problem == NULL) {
            printf("  ok    %s\n", TESTS[i].name);
        } else {
            printf("  FAIL  %s -> %s\n", TESTS[i].name, problem);
            failed++;
        }
    }

    printf("\n%d/%d tests passed\n", total - failed, total);
    return failed == 0 ? 0 : 1;
}
