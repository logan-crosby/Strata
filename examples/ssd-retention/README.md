# SSD conversation retention and save-first handoff

**Experimental reference branch for Strata 0.2.33, engine 0.1.83.** Based on [4f07a6b1](https://github.com/Niko1221/Strata/commit/4f07a6b1821ddb9f367ed113d68341d7761b1ceb). This branch shares a single-slot prototype for discussion. Use a new disposable cache directory for tests. The upstream installation instructions target released builds.

A single GPU can serve several long conversations in sequence. A switch becomes expensive if the outgoing image and the returning image each fit in the RAM budget but their sum does not. A second problem occurs when short sessions evict a long prefix from disk.

## Walk through the changes

- [Engine integration](../../engine/src/program/generate.cpp). Look for `stage_parked` and `defer_handoff`. On a constrained exchange, stage the returning RAM image if needed, move eligible parked images to SSD and save the outgoing state before allocating the return image. Check the cache budget and physical RAM separately. A protected transfer can defer if storage or memory is insufficient.
- [Spill manager](../../engine/include/strata/core/conversation_spill.hpp). Reserve disk space for handoffs. Keep the source available through restore. Account for payloads and indexes in priority mode. [RAM cache](../../engine/include/strata/core/conversation_cache.hpp) exposes eligible victims and protects the selected donor.
- [Retention policy](../../engine/include/strata/core/retention.hpp). Use token count as a proxy for recomputation cost. Limit the space short entries can occupy. Prefer superseded entries, then short entries, then older access. Medium entries can displace large entries if projected medium occupancy stays within half of ordinary capacity. This avoids permanently pinning stale histories.

### Configuration and caveats

This historical branch changes the default write path to synchronous eviction. It can add latency. `STRATA_CONVERSATION_SPILL_SYNC=0` selects the background path. The explicit policy requires `STRATA_CONVERSATION_SPILL_SYNC=1`, a fingerprinted persistent tier, a RAM cache and no layer split. The native engine parameters used in the prototype are shown below. These are configuration details, not a complete launch command.

| Parameter | Example | Meaning |
|---|---:|---|
| `--conversation-cache-mib` | 14336 | RAM budget |
| `--conversation-spill-mib` | 140789 | Total SSD budget including reserve |
| `--conversation-spill-reserve-mib` | 28672 | Protected handoffs |
| `--conversation-spill-priority` | 1 | Enable size-aware retention |
| `--conversation-spill-min-tokens` | 8192 | Minimum ordinary SSD admission |
| `--conversation-spill-small-mib` | 16384 | Ceiling for ordinary entries below 32,768 tokens |

The compatibility path recognizes the historical 77,824 and 140,789 MiB budgets with synchronous persistence. These are local choices. The explicit reserve must be at least 28,672 MiB and twice the RAM budget. The physical free-space floor is at least 4 GiB. The scaled tests call the file tier directly. They bypass launch-time limits.

A protected save still needs enough memory to capture the outgoing image. A full disk can defer a switch. Failed multi-file deletion can remove some victims before reporting an error. Retaining long histories can reduce short-session hit rates. Do not point experimental builds at irreplaceable data.

## Reproduce the file tests

From the repository root, use Bash, Python 3 and a C++20 compiler. Use a fresh scratch directory. Tests create synthetic data and leave it in the printed directory for inspection. No model, GPU or private data is required.

```bash
set -eu
out=$(mktemp -d)
echo "$out"
for case in handoff_test reserve_test native_test alternate retention_probe priority; do
  src=$case
  flag=""
  if [ "$case" = priority ]; then src=retention_probe; flag=-DLOCAL_PRIORITY; fi
  c++ -std=c++20 -O2 -pthread $flag -Iengine/include "examples/ssd-retention/$src.cpp" engine/src/core/conversation_file.cpp -o "$out/$case"
  "$out/$case" "$out/$case-data" 2>"$out/$case.log"
  echo "Passed $case"
done
python3 -B tools/check_no_ggml.py --sources
python3 -B tools/check_no_ggml.py "$out"/{handoff_test,reserve_test,native_test,alternate,retention_probe,priority}
python3 -B tools/check_no_mmq.py "$out"/{handoff_test,reserve_test,native_test,alternate,retention_probe,priority}
```

### Results on macOS arm64, Apple Clang 21

| Same file-tier workload | Ordinary eviction | Priority enabled |
|---|---:|---:|
| Large histories before 1,000 short writes | 4/4 | 4/4 |
| Large histories recovered after writes and reopen | 0/4 | 4/4 |
| Medium returns amid stale large histories | 81/81 | 81/81 |

[The probe](retention_probe.cpp) checks restored token IDs and synthetic payloads. Ordinary budgets are 24 and 40 MiB. Priority mode adds a 16 MiB handoff reserve unavailable to ordinary writes and counts metadata. The two workloads are separate. For an upstream control, compile the same probe without `LOCAL_PRIORITY` against that checkout's headers and `conversation_file.cpp`. The unmodified [dcdffb05 snapshot](https://github.com/Niko1221/Strata/commit/dcdffb052c29d7268b7ada8e3e761ba32f438170) also returned 0/4 and 81/81.

The handoff, reserve, fault injection and alternating-transfer tests passed. Both alternating variants completed 30 protected saves and three reopens each. These checks cover CPU file behavior. They do not measure GPU throughput, restore latency, real session hit rates or end-to-end inference. The full serving binary and GPU backends were not rebuilt for this public branch. The code predates newer upstream storage changes.

AI assistance was used for implementation, testing and documentation. The reference code preserves the original storage logic. A machine-specific comment and a diagnostic label were generalized for publication. The upstream MIT license applies.
