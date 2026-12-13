# Branch Output {plugin-version} regression test (Linux)

- Work folder: {path of `<work>`}
- Build: {commit or plugin folder}, `osi-branch-output.so` SHA-256 {hash}
- OBS: {version}, built from `OBS-Studio-{version}-Sources.tar.gz` (SHA-256 {digest}) into {path of `<obs>/install`}
- Machine: {distribution and version, kernel, CPU, GPU, hardware encoders offered, compiler used for the builds}
- Date: {YYYY-MM-DD}

## Summary

{Counts of PASS / FAIL (new, known issue) / SKIP / BLOCKED, and the conclusion in two or three sentences.}

## Results

| ID | Case | Result | Notes |
|---|---|---|---|
| R01 | Startup and new filter | {result} | {short note} |
| M01 | Add and configure | {result} | {short note} |
| {ID; one row for every case, in the order `cases.md` lists the cases} | {case title} | {result} | {short note} |

## Failures

### {ID}: {one-line summary}

- Operation: {what was done}
- Expected: {Pass item}
- Actual: {what happened}
- Evidence: {files in this folder: log excerpts, ffprobe output, `coredumpctl info` output}
- Reproduced on retry: {yes / no}
- Related issue: {#N, new, or new (regression of #N)}

## Observations

Behavior worth noting that did not fail a case, grouped as below. Leave out an empty group.

- Environment
  - {A problem of the machine or the operation, and how it was worked around}
- OBS
  - {Behavior of OBS itself, and the evidence that OBS shows it without the plugin}
- Plugin, known issues
  - {Behavior matching an open issue or a closed issue labeled wontfix, with the case ID and the issue number}
- Plugin, no issue
  - {Behavior with no matching known issue, with the case ID and `regression of #N` when it matches a closed issue not labeled wontfix: either not judged a defect, with the reason, or a suspected defect marked as a new issue candidate}

## Not covered

- {Skipped case or item, and the missing prerequisite}
