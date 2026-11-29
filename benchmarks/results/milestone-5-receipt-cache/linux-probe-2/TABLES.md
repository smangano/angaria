# Step 5.2 Receipt-cache complete-cohort tables: linux-probe-2

This host cohort measured implementation `2138a94b0cd9b76aff7988d2761ed2c6167df77d`; final selected candidate is `52cdfec7ec1be36ac7066b16c164d19c354e61f1`. Each paired control below identifies its own exact baseline and framework version. Original collection/render commands independently reconstructed raw evidence. Every transferred archive then passed SHA256 verification against its original manifest before these tables were generated. No attempt or outlier is removed. Brackets are full observed ranges, not confidence intervals. Inputs, runs, hosts, layouts and workload families stay separate. Angaria records replay and optionally processing acknowledgments; nanomsg provides neither.

## linux-probe-2/before

GitHub hosted Linux x86_64; focused 64-byte receipt-cache optimization probe

Planned attempts: **36**; complete-population metrics: **True**.

Historical one-input ID/send/status workload. Six runs per revision/profile/case; 16,384 measured + 4,096 warmup, H=8,192, K=8. BASE=0.5.2 (`1126c47c6b4182c29691ab61b6f4916e37efe9e8`), HEAD=0.5.2 (`2138a94b0cd9b76aff7988d2761ed2c6167df77d`). Each percentage is the median/full range of the six same-round HEAD/BASE changes; it is not the ratio of unpaired medians.

Completed throughput (K messages/s)

| Case | Profile | BASE median [min, max] | HEAD median [min, max] | Paired HEAD change % [min, max] | Worse pairs / 6 |
| --- | --- | ---: | ---: | ---: | ---: |
| saturation-64 | public-recorded | 1,214.35 [1,042.44, 1,216.80] | 1,232.45 [702.87, 1,245.48] | 1.62 [-42.09, 18.63] | 1 |
| saturation-64 | public-acknowledged | 877.02 [867.14, 889.22] | 891.52 [871.47, 894.05] | 1.12 [-0.17, 3.07] | 1 |
| saturation-64 | nanomsg | 586.47 [499.76, 605.32] | 579.27 [506.80, 585.26] | -1.09 [-11.95, 6.06] | 3 |

Delivery p50 (microseconds)

| Case | Profile | BASE median [min, max] | HEAD median [min, max] | Paired HEAD change % [min, max] | Worse pairs / 6 |
| --- | --- | ---: | ---: | ---: | ---: |
| saturation-64 | public-recorded | 1.27 [1.26, 1.30] | 1.27 [1.26, 1.37] | 0.16 [-1.18, 7.13] | 3 |
| saturation-64 | public-acknowledged | 8.55 [8.40, 8.65] | 8.37 [8.31, 8.58] | -1.37 [-3.89, 0.25] | 1 |
| saturation-64 | nanomsg | 4.64 [4.52, 5.60] | 4.76 [4.55, 5.48] | -0.05 [-6.08, 18.39] | 3 |

Delivery p99 (microseconds)

| Case | Profile | BASE median [min, max] | HEAD median [min, max] | Paired HEAD change % [min, max] | Worse pairs / 6 |
| --- | --- | ---: | ---: | ---: | ---: |
| saturation-64 | public-recorded | 3.73 [3.12, 8.72] | 3.74 [3.48, 69.84] | 4.23 [-58.93, 1,739.86] | 4 |
| saturation-64 | public-acknowledged | 17.49 [16.03, 19.35] | 17.91 [15.58, 19.04] | -2.01 [-9.62, 10.03] | 2 |
| saturation-64 | nanomsg | 19.07 [17.46, 21.05] | 16.59 [11.90, 84.44] | -13.73 [-39.24, 324.95] | 2 |

Processing acknowledgment p50 (microseconds)

| Case | Profile | BASE median [min, max] | HEAD median [min, max] | Paired HEAD change % [min, max] | Worse pairs / 6 |
| --- | --- | ---: | ---: | ---: | ---: |
| saturation-64 | public-acknowledged | 8.93 [8.78, 9.04] | 8.75 [8.69, 8.97] | -1.36 [-3.82, 0.23] | 1 |

Processing acknowledgment p99 (microseconds)

| Case | Profile | BASE median [min, max] | HEAD median [min, max] | Paired HEAD change % [min, max] | Worse pairs / 6 |
| --- | --- | ---: | ---: | ---: | ---: |
| saturation-64 | public-acknowledged | 18.08 [16.42, 19.82] | 18.40 [15.99, 19.56] | -1.81 [-11.21, 10.49] | 3 |

A throughput decrease or latency increase is a regression direction. Mixed-sign paired ranges show variation; these six pairs are not a confidence interval or an endurance test.

