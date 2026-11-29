# Step 5.2 Receipt-cache complete-cohort tables: linux-probe-1

This host cohort measured implementation `427deee994014854ad18dd2e7add283ebc3fcf16`; final selected candidate is `52cdfec7ec1be36ac7066b16c164d19c354e61f1`. Each paired control below identifies its own exact baseline and framework version. Original collection/render commands independently reconstructed raw evidence. Every transferred archive then passed SHA256 verification against its original manifest before these tables were generated. No attempt or outlier is removed. Brackets are full observed ranges, not confidence intervals. Inputs, runs, hosts, layouts and workload families stay separate. Angaria records replay and optionally processing acknowledgments; nanomsg provides neither.

## linux-probe-1/before

GitHub hosted Linux x86_64; focused 64-byte receipt-cache optimization probe

Planned attempts: **36**; complete-population metrics: **True**.

Historical one-input ID/send/status workload. Six runs per revision/profile/case; 16,384 measured + 4,096 warmup, H=8,192, K=8. BASE=0.5.2 (`1126c47c6b4182c29691ab61b6f4916e37efe9e8`), HEAD=0.5.2 (`427deee994014854ad18dd2e7add283ebc3fcf16`). Each percentage is the median/full range of the six same-round HEAD/BASE changes; it is not the ratio of unpaired medians.

Completed throughput (K messages/s)

| Case | Profile | BASE median [min, max] | HEAD median [min, max] | Paired HEAD change % [min, max] | Worse pairs / 6 |
| --- | --- | ---: | ---: | ---: | ---: |
| saturation-64 | public-recorded | 905.17 [799.40, 919.43] | 891.29 [816.56, 935.98] | 1.19 [-11.18, 8.56] | 2 |
| saturation-64 | public-acknowledged | 760.89 [750.14, 787.17] | 753.82 [740.83, 782.36] | -0.54 [-4.64, 2.89] | 3 |
| saturation-64 | nanomsg | 892.98 [846.27, 899.61] | 871.22 [830.30, 890.87] | -1.14 [-7.70, 4.36] | 4 |

Delivery p50 (microseconds)

| Case | Profile | BASE median [min, max] | HEAD median [min, max] | Paired HEAD change % [min, max] | Worse pairs / 6 |
| --- | --- | ---: | ---: | ---: | ---: |
| saturation-64 | public-recorded | 1.28 [1.24, 7.43] | 1.26 [1.24, 1.35] | -1.82 [-82.77, 8.61] | 1 |
| saturation-64 | public-acknowledged | 10.20 [9.73, 10.40] | 10.29 [9.87, 10.49] | 0.45 [-3.26, 6.39] | 3 |
| saturation-64 | nanomsg | 5.93 [3.65, 6.47] | 5.38 [3.53, 5.73] | -6.80 [-44.20, 48.84] | 2 |

Delivery p99 (microseconds)

| Case | Profile | BASE median [min, max] | HEAD median [min, max] | Paired HEAD change % [min, max] | Worse pairs / 6 |
| --- | --- | ---: | ---: | ---: | ---: |
| saturation-64 | public-recorded | 2.88 [2.63, 13.15] | 2.87 [2.52, 3.17] | -4.93 [-75.87, 12.75] | 1 |
| saturation-64 | public-acknowledged | 20.10 [19.07, 21.00] | 20.17 [19.18, 21.28] | 0.68 [-3.17, 6.02] | 3 |
| saturation-64 | nanomsg | 26.51 [16.41, 412.30] | 30.21 [10.69, 147.86] | -2.94 [-95.82, 800.90] | 3 |

Processing acknowledgment p50 (microseconds)

| Case | Profile | BASE median [min, max] | HEAD median [min, max] | Paired HEAD change % [min, max] | Worse pairs / 6 |
| --- | --- | ---: | ---: | ---: | ---: |
| saturation-64 | public-acknowledged | 10.68 [10.20, 10.88] | 10.77 [10.33, 10.96] | 0.43 [-3.29, 6.27] | 3 |

Processing acknowledgment p99 (microseconds)

| Case | Profile | BASE median [min, max] | HEAD median [min, max] | Paired HEAD change % [min, max] | Worse pairs / 6 |
| --- | --- | ---: | ---: | ---: | ---: |
| saturation-64 | public-acknowledged | 20.68 [19.56, 21.48] | 20.68 [19.68, 21.81] | 0.78 [-2.93, 5.32] | 3 |

A throughput decrease or latency increase is a regression direction. Mixed-sign paired ranges show variation; these six pairs are not a confidence interval or an endurance test.

