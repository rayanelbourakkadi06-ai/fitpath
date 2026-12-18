# fitpath: a week-by-week path to your goal weight

[![ci](https://github.com/rayanelbourakkadi06-ai/fitpath/actions/workflows/ci.yml/badge.svg)](https://github.com/rayanelbourakkadi06-ai/fitpath/actions/workflows/ci.yml)
[![ci-website](https://github.com/rayanelbourakkadi06-ai/fitpath/actions/workflows/ci-website.yml/badge.svg)](https://github.com/rayanelbourakkadi06-ai/fitpath/actions/workflows/ci-website.yml)

**Course:** Software Development and Operation, Constructor University Bremen (Prof. Mariana Macedo)
**Author:** Rayan ([@rayanelbourakkadi06-ai](https://github.com/rayanelbourakkadi06-ai))

fitpath is a small C program that takes a person's profile and goal weight
and projects, **week by week**, how their weight and daily calorie target
change until the goal is reached. Around that program this repository
builds the full DevOps chain from the course: unit tests, a Docker image,
Kubernetes Jobs, a web front end, a Kubernetes Deployment, and GitHub
Actions pipelines that test and publish everything on every push.

> fitpath gives an **estimate based on a standard formula. It is not medical advice.**

I wrote this README to document what each piece does, how to run it, and why it's set up the way it is for the course.

---

## Contents

1. [The idea and its rules](#1-the-idea-and-its-rules)
2. [Architecture](#2-architecture)
3. [What is in the repository](#3-what-is-in-the-repository)
4. [Setup (macOS, Windows, Linux)](#4-setup)
5. [Run it, level by level](#5-run-it-level-by-level)
6. [Why each component exists (course concepts)](#6-why-each-component-exists)
7. [Testing strategy](#7-testing-strategy)
8. [Troubleshooting](#8-troubleshooting)
9. [What I learned](#9-what-i-learned)
10. [Sources](#10-sources)

---

## 1. The idea and its rules

A simple calorie calculator is one formula. fitpath is a **simulation**: the
answer for week 10 depends on what happened in weeks 1 to 9, because a
lighter body burns less energy.

### Inputs (seven `key=value` pairs, any order, all required)

| Key        | Allowed values                                               |
|------------|--------------------------------------------------------------|
| `sex`      | `m` or `f`                                                   |
| `age`      | 16 to 100, whole years                                       |
| `height`   | 120 to 230 cm                                                |
| `weight`   | 35 to 300 kg (decimals allowed)                              |
| `goal`     | 35 to 300 kg (decimals allowed)                              |
| `activity` | `sedentary` ×1.2, `light` ×1.375, `moderate` ×1.55, `active` ×1.725 |
| `pace`     | `slow` 0.25 kg, `normal` 0.5 kg, `fast` 0.75 kg per week     |

### The rules, repeated every week

1. **BMR** (resting burn, Mifflin-St Jeor): `10·weight + 6.25·height − 5·age`, then **+5** for men or **−161** for women.
2. **Daily burn** = BMR × activity factor.
3. **Direction:** a goal below the current weight is a **cut**, a goal above it is a **bulk**.
4. **Target calories** = burn ∓ pace × 7700 / 7, because 1 kg of body fat ≈ 7700 kcal.
5. **Safety floor (cut only):** never eat below **BMR × 1.1**. If the target would be lower, the floor is used instead, the real weekly loss shrinks, and the week is marked **`F`**.
6. **New weight** = old weight ∓ change. The last week stops **exactly** at the goal, never past it.
7. **Stop** when the goal is reached, or after **52 weeks**. In that case fitpath shows where you would be and suggests setting a nearer goal or keeping it with more activity.

Because the weight changes, the BMR changes too, so every week is
recalculated. That's why real diets slow down over time, and why the table
shows the BMR falling.

**An interesting consequence of the rules:** for a *sedentary* person the
gap between burn (×1.2) and floor (×1.1) is only 0.1 × BMR, roughly
120 kcal a day, or about 0.11 kg a week, whatever pace they pick. The
**activity level, not the pace, is the bottleneck**. The same woman with
`activity=active` can lose about 0.68 kg a week.

### Output

```text
$ ./fitpath sex=m age=25 height=180 weight=90 goal=85 activity=moderate pace=normal
fitpath projection (cut 90.0 -> 85.0 kg) - an estimate, not medical advice
week   weight    bmr   burn  target  change  note
   1    89.50   1905   2953    2403   -0.50
   2    89.00   1900   2945    2395   -0.50
 ...
  10    85.00   1860   2883    2333   -0.50
result: goal 85.0 kg reached in 10 weeks

```

### Exit codes, grouped by tens

The first digit tells a script **what kind** of problem happened.

| Code | Meaning | Group |
| --- | --- | --- |
| 0 | goal reached | ok |
| 10 | missing key | 1x = the command line is malformed |
| 11 | unknown key |  |
| 12 | the same key given twice |  |
| 13 | argument not in `key=value` form |  |
| 20 | not a number (e.g. `90kg`, `-80`, `31.5` for age) | 2x = a value is wrong |
| 21 | number out of range |  |
| 22 | unknown word (e.g. `activity=couch`) |  |
| 30 | goal equals current weight | 3x = valid input, but no normal answer |
| 31 | goal not reached within 52 weeks |  |

---

## 2. Architecture

```mermaid
flowchart LR
    subgraph C["C program"]
        core["fitpath_core.c/.h<br/>formulas, parser, weekly loop"]
        cli["fitpath.c<br/>argv → table, exit code"]
        unit["test_fitpath.c<br/>28 tests in 13 categories"]
        cli --> core
        unit --> core
    end

    subgraph D["Dockerfile (multi-stage)"]
        compile["compile<br/>alpine + gcc, -Werror"] --> verify["verify<br/>runs unit tests"]
        verify --> runtime["runtime<br/>FROM scratch, 355 kB<br/>fitpath:1.0"]
        verify --> web["web<br/>distroless python<br/>fitpath-web:1.0"]
    end

    subgraph K["Kubernetes (minikube)"]
        job["Job: one pod"]
        bad["Job-bad: fails, no retry"]
        sweep["Indexed Job: 4 pods"]
        cron["CronJob: Mondays 07:00"]
        dep["Deployment: 2 web pods"] --- svc["Service :30080"]
    end

    browser["Browser<br/>index.html wizard"] -->|POST /api/project| server["server.py"]
    server -->|"docker run fitpath:1.0 (laptop)"| runtime
    runtime --> job & bad & sweep & cron
    web --> dep

    subgraph G["GitHub Actions"]
        lint --> build["build + unit + test.sh"] --> kube["Kubernetes tests"] --> publish["publish to ghcr.io (main only)"]
        cw["ci-website: static checks + test-web.sh"]
    end

```

**How a request flows (laptop):** browser → `server.py` → `docker run --rm fitpath:1.0 key=value ...` → the table on stdout and the exit code → parsed into JSON → drawn as a chart.

**How a request flows (Kubernetes):** browser → Service `fitpath-web` (port 30080) → one of 2 ready pods → `server.py` runs the `fitpath` binary *inside the same container* (there is no Docker inside a pod).

---

## 3. What is in the repository

| File | What it is | Why it exists |
| --- | --- | --- |
| `fitpath_core.h` / `fitpath_core.c` | Types, constants, exit codes; formulas, `key=value` parser, weekly projection loop | The logic never prints or exits, so tests can call it directly |
| `fitpath.c` | Command-line front end | Connects the core to the outside world: argv in, table and exit code out |
| `test_fitpath.c` | 28 C tests in 13 categories (unit, smoke, sanity, regression, acceptance, validation, security, performance, integration, system, end-to-end, UI, API) | Checks the formulas, the promises to the user, and the CLI logic in-process |
| `Dockerfile` | 4 stages: compile → verify → web / runtime | Builds, **tests**, and packages the program into small non-root images |
| `.dockerignore` | Allow-list of the files the build may see | Nothing else (secrets, `.git`, junk) can enter the build |
| `test.sh` | 18 end-to-end checks against the container | Tests the finished product the way a user runs it: text **and** exit code |
| `Job.yaml` | Kubernetes Job, one pod | Runs fitpath once and completes |
| `Job-bad.yaml` | A Job that is supposed to fail | Proves the failure path: exit 22, `backoffLimit: 0`, no retries |
| `Job-sweep.yaml` | Indexed Job, 4 completions, 2 in parallel | **Many pods**: one person, goals 70/71/72/73 kg |
| `CronJob.yaml` | Weekly "weigh-in" every Monday 07:00 Berlin | Scheduled, repeating work |
| `server.py` | Web server, Python standard library only | JSON API in front of fitpath, safe subprocess call |
| `index.html` | 3-step wizard with an SVG weight chart | The user interface |
| `test-web.sh` | 13 integration checks of the web API | Tests the whole chain browser → server → fitpath |
| `Deployment-web.yaml` / `Service-web.yaml` | 2 always-on web pods behind one address | Long-running service with health checks and self-healing |
| `.github/workflows/ci.yml` | Main pipeline | lint → build + test → Kubernetes → publish |
| `.github/workflows/ci-website.yml` | Web pipeline | Static checks + `test-web.sh` when web files change |

---

## 4. Setup

You need: **git**, **Docker**, a **C compiler**, **Python 3**, **kubectl** and **minikube**.

### macOS

```bash
xcode-select --install                 # C compiler (clang, also answers to "gcc")
brew install --cask docker             # then open Docker Desktop once
brew install kubectl minikube python

```

### Windows

Use **WSL 2 (Ubuntu)**. The bash scripts and the C build are Linux tools.

1. In PowerShell (as administrator): `wsl --install`, then restart.
2. Install **Docker Desktop** and turn on *Settings → Resources → WSL integration* for Ubuntu.
3. In the Ubuntu terminal, follow the Linux steps below (skip the Docker install).

### Linux (Ubuntu/Debian)

```bash
sudo apt update && sudo apt install -y build-essential python3 curl git
# Docker Engine: https://docs.docker.com/engine/install/
# kubectl:       https://kubernetes.io/docs/tasks/tools/
curl -LO https://storage.googleapis.com/minikube/releases/latest/minikube-linux-amd64
sudo install minikube-linux-amd64 /usr/local/bin/minikube

```

### Get the code

```bash
git clone https://github.com/rayanelbourakkadi06-ai/fitpath.git
cd fitpath

```

---

## 5. Run it, level by level

Each level builds on the one before. The expected output shown is real output.

### Level 1: the C program and unit tests

```bash
gcc -std=c11 -Wall -Wextra -Werror -pedantic -o fitpath fitpath.c fitpath_core.c -lm
gcc -std=c11 -Wall -Wextra -Werror -pedantic -o test_fitpath test_fitpath.c fitpath_core.c -lm
./test_fitpath

```

Expected:

```text
  ok    unit: bmr for a man
  ok    unit: bmr for a woman
  ...
  ok    unit: parse: unknown words
  ok    smoke: a projection runs
  ok    sanity: results move the right way
  ok    regression: reference 10-week cut
  ok    acceptance: floor, goal, no overshoot (384 profiles)
  ok    security: hostile input and edges
  ok    performance: 1000 year-long runs < 1 s
  ok    validation: input rules accepted/refused
  ok    integration: parser + projection pipeline
  ok    integration: CLI called in-process
  ok    system: whole program meets R1-R4
  ok    end-to-end: user journeys incl. fix and retry
  ok    ui: table header, rows, usage help
  ok    api: exit-code and stdout/stderr contract
  ok    security: oversized, nan/inf, shell syntax

28/28 tests passed

```

(The test file compiles the CLI code in, so no separate `./fitpath` is needed.)

Try the rules yourself:

```bash
./fitpath sex=f age=30 height=160 weight=50 goal=49 activity=sedentary pace=fast   # F = safety floor
./fitpath sex=f age=40 height=160 weight=90 goal=50 activity=sedentary pace=slow; echo "exit $?"   # 52-week limit -> exit 31
./fitpath sex=m age=25 height=180 weight=90 goal=85 activity=couch pace=normal; echo "exit $?"     # exit 22

```

### Level 2: Docker

```bash
docker build --build-arg VERSION=1.0 -t fitpath:1.0 .   # the tests run INSIDE the build

```

Expected (the important lines; `--progress=plain` shows them all):

```text
#10 [verify 1/1] RUN ./test_fitpath
...
28/28 tests passed
#12 naming to docker.io/library/fitpath:1.0 done

```

```bash
docker image ls fitpath:1.0        # fitpath  1.0  ...  355kB

```

Run it like any command:

```bash
docker run --rm fitpath:1.0 sex=m age=25 height=180 weight=90 goal=85 activity=moderate pace=normal

```

Expected:

```text
fitpath projection (cut 90.0 -> 85.0 kg) - an estimate, not medical advice
week   weight    bmr   burn  target  change  note
   1    89.50   1905   2953    2403   -0.50
   2    89.00   1900   2945    2395   -0.50
   3    88.50   1895   2937    2387   -0.50
   4    88.00   1890   2930    2380   -0.50
   5    87.50   1885   2922    2372   -0.50
   6    87.00   1880   2914    2364   -0.50
   7    86.50   1875   2906    2356   -0.50
   8    86.00   1870   2898    2348   -0.50
   9    85.50   1865   2891    2341   -0.50
  10    85.00   1860   2883    2333   -0.50
result: goal 85.0 kg reached in 10 weeks

```

A wrong value is refused with an exit code (note `pace` takes a word, not a number):

```bash
docker run --rm fitpath:1.0 sex=m age=20 height=180 weight=90 goal=85 activity=moderate pace=0.5; echo "exit $?"

```

```text
error: pace: unknown value '0.5'
exit 22

```

End-to-end checks against the image:

```bash
./test.sh fitpath:1.0

```

Expected (end of output):

```text
  PASS  image runs as a non-root user (65532:65532)
  PASS  image has a version label (1.0)

test.sh: 18/18 checks passed (log: results/test-sh.log)

```

### Level 3: Kubernetes Jobs (one pod, a failing pod, many pods, CronJob)

```bash
minikube start
minikube image load fitpath:1.0

kubectl apply -f Job.yaml
kubectl wait --for=condition=complete job/fitpath-cut --timeout=90s
kubectl logs job/fitpath-cut | tail -1           # result: goal 85.0 kg reached in 10 weeks

kubectl apply -f Job-bad.yaml
kubectl wait --for=condition=failed job/fitpath-bad --timeout=90s
kubectl logs job/fitpath-bad                     # error: activity: unknown value 'couch'

kubectl apply -f Job-sweep.yaml
kubectl wait --for=condition=complete job/fitpath-goal-sweep --timeout=120s
kubectl get pods -l job-name=fitpath-goal-sweep  # 4 pods, Completed

kubectl apply -f CronJob.yaml
kubectl create job weighin-now --from=cronjob/fitpath-weekly-weighin
kubectl wait --for=condition=complete job/weighin-now --timeout=90s
kubectl get jobs

```

Expected `kubectl get jobs`:

```text
NAME                 STATUS     COMPLETIONS
fitpath-cut          Complete   1/1
fitpath-goal-sweep   Complete   4/4
fitpath-bad          Failed     0/1
weighin-now          Complete   1/1

```

Results of the 4 sweep pods (one person, four goals):

```text
index 0: result: goal 70.0 kg reached in 40 weeks
index 1: result: goal 71.0 kg reached in 38 weeks
index 2: result: goal 72.0 kg reached in 36 weeks
index 3: result: goal 73.0 kg reached in 34 weeks

```

Clean up: `kubectl delete job,cronjob -l app=fitpath`

### Level 4: the website

```bash
python3 server.py                  # uses the Docker image fitpath:1.0
# open http://127.0.0.1:8080
./test-web.sh fitpath:1.0          # starts its own server on port 8099

```

Expected: `test-web.sh: 13/13 checks passed`.

The page is a 3-step wizard (about you → your weight → how you live). It
checks every field instantly, says whether your goal is a cut or a bulk,
then draws your path as an SVG chart. Weeks slowed by the safety floor
show as terracotta rings.

Settings (environment variables): `FITPATH_IMAGE` (default `fitpath:1.0`),
`FITPATH_BIN` (run a binary directly instead of Docker), `HOST`, `PORT`,
`FITPATH_TIMEOUT`.

### Level 5: the website as a Kubernetes Deployment

```bash
docker build --target web -t fitpath-web:1.0 .
minikube image load fitpath-web:1.0
kubectl apply -f Deployment-web.yaml -f Service-web.yaml
kubectl rollout status deployment/fitpath-web
minikube service fitpath-web --url          # open this URL in the browser

```

Watch it heal itself:

```bash
kubectl delete "$(kubectl get pods -l app=fitpath-web -o name | head -1)" --wait=false   # delete ONE pod
kubectl get pods -l app=fitpath-web -w      # a replacement pod appears within seconds (Ctrl-C to stop)

```

### Level 6: CI/CD

Every push to `main` runs both pipelines on GitHub. You can see them in the
**Actions** tab, and the badges at the top show the latest result. Images
are published as:

* `ghcr.io/rayanelbourakkadi06-ai/fitpath:1.0` (plus `latest` and `sha-<commit>`)
* `ghcr.io/rayanelbourakkadi06-ai/fitpath-web:1.0`

```bash
docker run --rm ghcr.io/rayanelbourakkadi06-ai/fitpath:1.0 sex=m age=25 height=180 weight=90 goal=85 activity=moderate pace=normal

```

---

## 6. Why each component exists

### The C program: separation of concerns

The calculation (`fitpath_core.c`) is separate from the command line
(`fitpath.c`). **So the tests can call the core functions directly and check
the numbers they return, without running the program or reading its
printed output.** In `test_fitpath.c` (lines 44-46) I still used `#include "fitpath.c"` to test the CLI helpers directly in-process during test runs, while keeping `fitpath_core.c` standalone for normal builds and direct core calls.

It is compiled with `-Wall -Wextra -Werror -pedantic`: every warning is an
error. This caught a real bug. `<math.h>` already defines a macro called
`FP_NORMAL`, and my enum used the same name. With only a warning, the
program would still build, but `case FP_NORMAL:` would silently become
`case 4:`, so `pace=normal` would behave like `slow`. `-Werror` turned it
into a failed build, so the bug could not ship. The fix was renaming my
prefix to `FIT_`.

### Docker: containerization

A container packages the program **with everything it needs**, so it
runs the same on my Mac, on a classmate's Windows laptop, in Kubernetes
and in GitHub Actions.

* **Multi-stage build.** The compiler (Alpine + gcc, ~200 MB) is used only to
build. The final image is `FROM scratch`, an empty image, only **355 kB**:
no shell, no package manager, no C library, nothing but the program. Less software means a smaller attack surface.
* **Static binary.** It needs no C library at runtime, so it can run on an
image that has none. That is what makes `scratch` possible.
* **Test stage.** The `runtime` stage copies the program **from `verify`**,
because verify is the stage where the tests run. If a test fails, the
build stops and nothing gets shipped. If runtime copied from `compile`
instead, you could ship a binary that never passed the tests. In fact
BuildKit skips stages nothing depends on, so the tests would not even run.
* **Non-root, numeric user (`65532:65532`).** If someone broke in, they
would not be root. `scratch` has no user list, so it has to be a number
anyway. The number also lets Kubernetes' `runAsNonRoot` check this
without looking inside the image (hadolint rule DL3066).
* **VERSION label.** Shows which version an image is, checked by `test.sh`.
* **`.dockerignore` as an allow-list.** Everything is ignored by default
(`*`) and only the files the build needs are let back in with `!`. That
way secrets, `.git`, build junk and any new files added later never end
up in the build context by accident. The context also stays small and
caching works better.

### Kubernetes: orchestration and Infrastructure as Code

Kubernetes runs containers for you and keeps them in the state the YAML
files describe. That's **Infrastructure as Code (IaC)**: the setup lives in
version-controlled files, not in commands someone typed once.

* **Job vs Deployment.** fitpath is a batch program: calculate, print, exit.
A **Job** runs it to completion. The web server should never stop, so it
is a **Deployment**, which keeps 2 copies alive and replaces any that die.
* **`backoffLimit: 0` on the failing Job.** It allows no retries, so one failed
pod means the Job is Failed. That's right for bad input, because the same
input fails the same way every time. A real crash (e.g. a node dying)
might deserve a retry, which is why `Job.yaml` keeps `backoffLimit: 2`.
`restartPolicy: Never` only means "make a new pod instead of restarting
the container". It does not stop retries by itself.
* **Indexed Job (many pods).** `completions: 4` means 4 pods must succeed
in total. `parallelism: 2` lets at most 2 run at once, so pods 2 and 3
waited until 0 and 1 had finished. Each pod gets an index; since the
scratch image has no shell, Kubernetes itself puts the index into the
arguments: `goal=7$(GOAL_INDEX)` becomes goal=70 to 73.
* **CronJob.** Repeating work on a schedule (`0 7 * * 1` = Monday 07:00,
Berlin time), with `concurrencyPolicy: Forbid` so two runs never overlap.
* **Probes.** *Readiness* asks "may this pod receive traffic yet?" and
*liveness* asks "is it still healthy, or should it be restarted?". Both
call `/healthz`.
* **Service.** Pods come and go and get new IP addresses. The Service gives
one fixed address and spreads requests over the ready pods.
* **Security on every pod.** Non-root, no privilege escalation, read-only
filesystem, all Linux capabilities dropped, and CPU/memory **requests**
(what the scheduler reserves) and **limits** (the ceiling).

### The web server: safe integration

* The command is passed to `subprocess` as a **list**: each item goes to
the program as one argument, with no shell in between, so `;` or `$( )`
in a value is just text. The injection test showed that
`m;touch /tmp/fpx` reached fitpath as plain text, was rejected (exit 22),
and no file was created.
* Input is checked on the page, in the server **and** in fitpath. Anyone can
skip the page and send requests with curl or a script. The page check is
for friendly, instant feedback; the server and fitpath checks are the real
protection.
* Exit codes become HTTP codes. Exit 31 means the input was fine and the
projection worked, the answer is just "not within a year", so it is
**200**. Exit 22 means the request itself was wrong, which is exactly what
**400 Bad Request** means. Anything else (e.g. Docker can't start) is our
fault: **500**.

### GitHub Actions: CI/CD

**Continuous Integration** means every push is built and tested
automatically. **Continuous Delivery** means a tested result is published
automatically.

```text
lint ──► build-and-test ──► kubernetes-test ──► publish (main only)

```

* **Stages in order, each needing the one before.** A broken commit is
stopped as early and cheaply as possible.
* **Build once.** The image is built once and passed on as an artifact, so
we ship exactly what was tested. A rebuild could come out different (new
base image, new packages) and would be untested.
* **Publish only from `main`.** A pull request is unreviewed work in
progress, maybe from a stranger's fork. Publishing only from main means
the registry only holds tested, merged code, and PRs never get write
access to packages.
* **Lower-case owner.** `ghcr.io` rejects upper-case names, so the image path
is built from `${{ github.repository_owner }}` converted to lower case,
never a hard-coded name.
* **Pinned versions.** Every action is pinned (e.g. `actions/checkout@v7.0.1`).
* **`shell: bash`.** This makes GitHub add `-o pipefail`. Without it,
`docker build ... | tee log` would report tee's success even if the
build failed: a fake green run.
* **Artifacts.** Test logs are uploaded even when something fails, because
that's exactly when they are needed.

---

## 7. Testing strategy

| Type | Where | What it proves |
| --- | --- | --- |
| **Unit** (14 tests) | `test_fitpath.c`, run on the runner **and** inside `docker build` | Each formula and rule gives the hand-calculated number; every kind of bad input gets the right code |
| **Smoke + sanity** (2) | `test_fitpath.c` | It runs at all; heavier means higher BMR, faster pace never takes longer |
| **Acceptance** (1) | `test_fitpath.c` | Over 384 profiles: a cut never goes below the floor, no week passes the goal, a reached goal lands exactly |
| **Security** (1) | `test_fitpath.c` | `m;rm`, `1e999`, `0x5A` are refused; age 16/100 accepted, 15/101 refused; error text never overflows |
| **Performance** (1) | `test_fitpath.c` | 1000 year-long projections in under 1 second |
| **Validation** (1) | `test_fitpath.c` | Missing, unknown and duplicate keys, bad format, non-numbers, out-of-range values, unknown words, goal == weight |
| **C integration** (2) | `test_fitpath.c`, CLI compiled into the test | Parser + projection joined; the real CLI code prints the right result and exits 0 / 10 / 22 / 31 |
| **System** (1) | `test_fitpath.c` | The whole program against requirements R1-R4 (table + result, errors on stderr, floor marked F, 52-week stop with hint) |
| **End-to-end** (1) | `test_fitpath.c` | User journeys: a bulk, a mistyped input fixed and re-run, goal == weight |
| **UI** (1) | `test_fitpath.c` | Table header, column names, row format, line count, usage help |
| **API** (1) | `test_fitpath.c` | CLI contract: every exit code 0-31, errors on stderr, results on stdout |
| **End-to-end** (18 checks) | `test.sh` | The finished container: output text **and** exit codes, key order, stderr vs stdout, non-root user, version label |
| **Integration** (13 checks) | `test-web.sh` | Browser → server → fitpath → JSON, error mapping, shell-injection attempt |
| **Static analysis** | hadolint, `gcc -Werror`, shellcheck, actionlint | Mistakes found without running anything |
| **Smoke** | `/healthz`, `kubectl rollout status`, readiness probes | "Is it up at all?" before deeper tests |
| **System / deployment** | Kubernetes job in CI | One pod, failing pod, 4 parallel pods, CronJob, web Deployment, self-healing after deleting a pod |
| **Regression** | `test_fitpath.c` pins the full 10-week reference table; everything runs on every push | A change that breaks the maths turns CI red |

**The tests can fail.** This was checked on purpose: in a copy of the code,
7700 kcal/kg was changed to 7000. 4 tests failed (3 unit + the regression test), and `docker build`
stopped with no image created.

**Why `test.sh` checks the exit code and not only the text:** the program
can print the right text and still crash or return a non-zero code. CI and
scripts only look at the exit code to decide pass or fail, so checking it
means a broken run can't sneak through just because the output looked OK.
Our grouped codes also tell *why* it failed.

---

## 8. Troubleshooting

| Problem | Fix |
| --- | --- |
| `Cannot connect to the Docker daemon` | Start Docker Desktop and wait until it says *running* |
| `zsh: ... -std=c11 -Wall` gives a strange error | zsh does not split variables into words. Type the flags out in full |
| Pod stuck in `ErrImageNeverPull` | The image is not inside minikube yet: `minikube image load fitpath:1.0` (and `fitpath-web:1.0`) |
| `kubectl` says connection refused | `minikube start` |
| Web page says *Could not reach the fitpath server* | `server.py` is not running, or uses another port |
| Web page shows *fitpath failed to run* | The image is missing (`docker build -t fitpath:1.0 .`) or Docker is not running |
| `test-web.sh: server did not start` | Port 8099 is busy: `./test-web.sh fitpath:1.0 8123` |
| A CI run is red | Open the run in the Actions tab, click the red step, then download the `test-results-*` artifact |
| `minikube service --url` hangs on Mac | Keep that terminal open: it runs a tunnel |
| Image pull warning `linux/amd64` on an Apple-silicon Mac | The ghcr image is built for amd64; Docker emulates it, which works but is slower |

---

## 9. What I learned

- **Keeping the math separate from the input/output makes testing much easier.** `fitpath_core.c` only calculates and returns numbers, so my tests can check exact values instead of reading printed text.
- **`-Werror` caught a real bug.** My enum `FP_NORMAL` clashed with a macro of the same name in `<math.h>`. Without `-Werror` it would have compiled and `pace=normal` would have behaved like `slow`. I renamed everything to `FIT_`.
- **I was wrong about the safety floor at first.** I thought a high BMR was what made losing weight slow. It's actually the small gap between 1.2 and 1.1 for sedentary people, so activity matters more than pace.
- **A Docker build can be a test.** The final image copies the binary from the `verify` stage, so if a test fails, no image gets built.
- **Exit codes matter.** CI, scripts and Kubernetes only look at the exit code to decide if something passed or failed, so giving every error its own code made the later tests simpler.
- **Kubernetes has a different object for each kind of work:** a Job runs once and finishes, a CronJob repeats on a schedule, an Indexed Job splits work across several pods, and a Deployment keeps something running and restarts it if it dies.
- **My laptop and CI were not the same.** My local hadolint was older than the one in GitHub Actions, so CI failed on a rule my Mac didn't check (numeric `USER`).

---

## 10. Sources

* Class template (used as a requirements reference only):
`HABITS-Lab-MMacedo/HarderExponentialCalculation_DockerKubernetesGitActionsJenkins`
* Mifflin MD, St Jeor ST, et al. *A new predictive equation for resting energy
expenditure in healthy individuals.* American Journal of Clinical Nutrition,
51(2):241–247, 1990. This is the BMR formula.
* Activity factors (1.2 to 1.725) and ≈7700 kcal per kg of body fat: widely
used rules of thumb in nutrition guidance. They are approximations.
* Docker documentation: multi-stage builds, `.dockerignore`
* Kubernetes documentation: Jobs, Indexed Jobs, CronJobs, Deployments,
Services, probes, security context
* GitHub Actions documentation: workflow syntax, artifacts, publishing to
GitHub Container Registry
* Google distroless image `gcr.io/distroless/python3-debian12` (web image only)
* hadolint, shellcheck and actionlint

---

## Use of AI

I used an AI assistant in this project: it generated a large part of the C code, the tests, the Dockerfile, the Kubernetes files and the GitHub Actions workflows, and helped me write this README.

What I did myself:

- chose the idea and the rules of the projection (BMR formula, safety floor, 52-week limit)
- ran every part locally (C build, Docker, minikube, the website) and fixed what broke
- worked through the CI failures until both pipelines were green
- went through each file so I can explain what it does and why it is there

The course allows AI use, so I am stating it openly here instead of hiding it.
