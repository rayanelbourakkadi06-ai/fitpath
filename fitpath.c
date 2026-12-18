/*
 * fitpath.c - command-line front end.
 *
 * All decisions live in fitpath_core.c. This file only connects the core
 * to the outside world: it reads argv, prints the table and turns the
 * core's status into the process exit code.
 *
 * Usage:
 *   fitpath sex=m age=25 height=180 weight=90 goal=80 activity=moderate pace=normal
 */
#include "fitpath_core.h"

#include <stdio.h>

static const char *const USAGE =
    "usage: fitpath sex=m|f age=16-100 height=120-230 weight=35-300 goal=35-300\n"
    "               activity=sedentary|light|moderate|active pace=slow|normal|fast\n"
    "keys may come in any order; all seven are required\n";

static void print_table(const struct fit_profile *profile,
                        const struct fit_plan *plan)
{
    const char *mode = profile->goal_kg < profile->weight_kg ? "cut" : "bulk";
    printf("fitpath projection (%s %.1f -> %.1f kg) - an estimate, not medical advice\n",
           mode, profile->weight_kg, profile->goal_kg);
    printf("%4s  %7s  %5s  %5s  %6s  %6s  %s\n",
           "week", "weight", "bmr", "burn", "target", "change", "note");

    for (int i = 0; i < plan->count; i++) {
        const struct fit_week *w = &plan->weeks[i];
        /* F = the safety floor stopped us eating less this week. */
        printf("%4d  %7.2f  %5.0f  %5.0f  %6.0f  %+6.2f%s\n",
               w->number, w->weight_kg, w->bmr, w->burn, w->target_kcal,
               w->change_kg, w->floor_hit ? "  F" : "");
    }
}

int main(int argc, char *argv[])
{
    struct fit_profile profile;
    struct fit_plan plan;
    char why[160] = "";

    enum fit_status status = fit_parse_args(argc - 1, argv + 1, &profile,
                                            why, sizeof why);
    if (status != FIT_OK) {
        fprintf(stderr, "error: %s\n", why);
        /* Usage help only for "wrong shape" problems; for a bad value the
         * one-line reason is clearer on its own. */
        if (status < FIT_ERR_NOT_NUMBER)
            fputs(USAGE, stderr);
        return status;
    }

    status = fit_project(&profile, &plan);
    if (status == FIT_ERR_SAME_WEIGHT) {
        fprintf(stderr, "error: goal equals current weight (%.1f kg), nothing to project\n",
                profile.weight_kg);
        return status;
    }

    print_table(&profile, &plan);

    const struct fit_week *last = &plan.weeks[plan.count - 1];
    if (status == FIT_OK) {
        printf("result: goal %.1f kg reached in %d week%s\n",
               profile.goal_kg, plan.count, plan.count == 1 ? "" : "s");
    } else {
        printf("result: after %d weeks weight is %.1f kg, goal %.1f kg not reached\n",
               FIT_MAX_WEEKS, last->weight_kg, profile.goal_kg);
        printf("hint: run fitpath again from weight=%.1f with a nearer goal, "
               "or keep the goal and raise activity or pace\n", last->weight_kg);
    }
    return status;
}
