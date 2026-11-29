# Step 5.2 Receipt-cache complete-cohort tables: linux-probe-3

This host cohort measured implementation `52cdfec7ec1be36ac7066b16c164d19c354e61f1`; final selected candidate is `52cdfec7ec1be36ac7066b16c164d19c354e61f1`. Each paired control below identifies its own exact baseline and framework version. Original collection/render commands independently reconstructed raw evidence. Every transferred archive then passed SHA256 verification against its original manifest before these tables were generated. No attempt or outlier is removed. Brackets are full observed ranges, not confidence intervals. Inputs, runs, hosts, layouts and workload families stay separate. Angaria records replay and optionally processing acknowledgments; nanomsg provides neither.

## linux-probe-3/before

GitHub hosted Linux x86_64; focused 64-byte receipt-cache optimization probe

Planned attempts: **36**; complete-population metrics: **True**.

Historical one-input ID/send/status workload. Six runs per revision/profile/case; 16,384 measured + 4,096 warmup, H=8,192, K=8. BASE=0.5.2 (`1126c47c6b4182c29691ab61b6f4916e37efe9e8`), HEAD=0.5.2 (`52cdfec7ec1be36ac7066b16c164d19c354e61f1`). Each percentage is the median/full range of the six same-round HEAD/BASE changes; it is not the ratio of unpaired medians.

Completed throughput (K messages/s)

| Case | Profile | BASE median [min, max] | HEAD median [min, max] | Paired HEAD change % [min, max] | Worse pairs / 6 |
| --- | --- | ---: | ---: | ---: | ---: |
| saturation-64 | public-recorded | 820.85 [652.80, 824.41] | 812.37 [786.42, 822.72] | -0.95 [-4.61, 26.03] | 5 |
| saturation-64 | public-acknowledged | 580.59 [575.44, 585.33] | 585.26 [538.13, 588.07] | 0.80 [-7.35, 1.49] | 2 |
| saturation-64 | nanomsg | 440.17 [434.31, 444.93] | 439.34 [394.63, 443.85] | -0.32 [-9.56, 1.79] | 4 |

Delivery p50 (microseconds)

| Case | Profile | BASE median [min, max] | HEAD median [min, max] | Paired HEAD change % [min, max] | Worse pairs / 6 |
| --- | --- | ---: | ---: | ---: | ---: |
| saturation-64 | public-recorded | 1.77 [1.77, 11.95] | 1.78 [1.77, 1.88] | 0.54 [-85.14, 5.63] | 5 |
| saturation-64 | public-acknowledged | 13.16 [13.05, 13.28] | 13.03 [12.97, 13.41] | -0.76 [-2.03, 1.91] | 2 |
| saturation-64 | nanomsg | 6.21 [6.18, 6.28] | 6.28 [6.20, 6.46] | 1.47 [-0.64, 3.12] | 4 |

Delivery p99 (microseconds)

| Case | Profile | BASE median [min, max] | HEAD median [min, max] | Paired HEAD change % [min, max] | Worse pairs / 6 |
| --- | --- | ---: | ---: | ---: | ---: |
| saturation-64 | public-recorded | 4.86 [4.33, 32.36] | 5.40 [4.24, 11.44] | 10.71 [-86.90, 130.22] | 4 |
| saturation-64 | public-acknowledged | 26.69 [25.33, 33.31] | 25.60 [24.85, 33.18] | -3.45 [-16.42, 10.09] | 2 |
| saturation-64 | nanomsg | 32.05 [26.76, 32.85] | 33.59 [28.45, 35.41] | 5.91 [-9.42, 11.99] | 5 |

Processing acknowledgment p50 (microseconds)

| Case | Profile | BASE median [min, max] | HEAD median [min, max] | Paired HEAD change % [min, max] | Worse pairs / 6 |
| --- | --- | ---: | ---: | ---: | ---: |
| saturation-64 | public-acknowledged | 13.73 [13.63, 13.86] | 13.60 [13.54, 13.99] | -0.77 [-1.96, 1.89] | 2 |

Processing acknowledgment p99 (microseconds)

| Case | Profile | BASE median [min, max] | HEAD median [min, max] | Paired HEAD change % [min, max] | Worse pairs / 6 |
| --- | --- | ---: | ---: | ---: | ---: |
| saturation-64 | public-acknowledged | 27.28 [26.05, 33.99] | 26.27 [25.43, 33.95] | -3.28 [-16.79, 9.91] | 2 |

A throughput decrease or latency increase is a regression direction. Mixed-sign paired ranges show variation; these six pairs are not a confidence interval or an endurance test.

