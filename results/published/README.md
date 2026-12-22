# Benchmark Dataset

This directory contains the results of the original CANBench experiment comparing the mutex queue and SPSC ring buffer implementations.

The experiment consists of 80 individual capture runs across four workloads, with ten paired trials per workload.

## Experiment configuration

| Parameter | Value |
|---|---|
| Interface | vcan0 |
| Architecture | ARM64 |
| Logical CPUs | 4 |
| Generator seed | 12345 |
| Measurement duration | 10 seconds |
| Warmup | 2 seconds |
| Cooldown | 1 second |
| Trial order | Alternating |
| Total runs | 80 |

## Files

| File | Description |
|---|---|
| [runs.csv](runs.csv) | Individual measurements from all 80 runs |
| [stat_summary.csv](stat_summary.csv) | Summary statistics and confidence intervals |
| [paired_comparison.csv](paired_comparison.csv) | Paired comparisons and permutation tests |
| [system_info.json](system_info.json) | Recorded environment and experiment configuration |
| [report.md](report.md) | Complete benchmark report |
| [charts/](charts/) | Performance visualizations |

## Provenance

The benchmark harness recorded Git revision
`26b081c228f49ba19bdec52a04da7991c5904699`.

The recorded working tree contained changes to `.gitignore` and untracked result directories. No tracked source modifications were reported.

The recorded experiment timestamp predates the Git commit timestamp. Both values have been preserved as recorded. Compiler flags for the original executables were not independently recorded.

The measurements were collected before subsequent repository restructuring and CLI improvements. The charts were regenerated from the saved statistical summaries during documentation cleanup. The published report was updated to include the frame delivery chart.

## Interpreting the results

The controlled workloads achieved complete frame delivery for both implementations.

During saturation testing, the generator achieved different transmission rates across implementations. The resulting throughput and delivery measurements should be interpreted alongside the actual offered traffic.

The experiment used virtual CAN inside a Linux virtual machine. Results will vary across systems and should not be interpreted as physical CAN bus performance.

## Reproduction

See the [project README](../../README.md) for installation instructions and the [benchmark methodology](../../docs/methodology.md) for details about the experimental procedure.

New benchmark runs write their results to `results/controlled/`, keeping this dataset separate from subsequent experiments.

## Data preparation

The published CSV uses repository relative paths in the `run_directory` column to remove machine specific directory prefixes. These paths identify the original experimental runs. Individual run directories and temporary binary captures are excluded from the published dataset.

All recorded measurement values remain unchanged.
