# Step 5.2 Reader/progress complete-cohort tables: linux-probe-1

This host cohort measured implementation `7e3b8baf60dd2520e19bdda3e039037cefde94c1`; final selected candidate is `7e3b8baf60dd2520e19bdda3e039037cefde94c1`. Each paired control below identifies its own exact baseline and framework version. Original collection/render commands independently reconstructed raw evidence. Every transferred archive then passed SHA256 verification against its original manifest before these tables were generated. No attempt or outlier is removed. Brackets are full observed ranges, not confidence intervals. Inputs, runs, hosts, layouts and workload families stay separate. Angaria records replay and optionally processing acknowledgments; nanomsg provides neither.

## linux-probe-1/before

GitHub hosted Linux x86_64; focused 64-byte reader/progress optimization probe

Planned attempts: **36**; complete-population metrics: **True**.

Historical one-input ID/send/status workload. Six runs per revision/profile/case; 16,384 measured + 4,096 warmup, H=8,192, K=8. BASE=0.5.2 (`84a0232ee78d0d36eb4b118a5164b16334c7c882`), HEAD=0.5.2 (`7e3b8baf60dd2520e19bdda3e039037cefde94c1`). Each percentage is the median/full range of the six same-round HEAD/BASE changes; it is not the ratio of unpaired medians.

Completed throughput (K messages/s)

| Case | Profile | BASE median [min, max] | HEAD median [min, max] | Paired HEAD change % [min, max] | Worse pairs / 6 |
| --- | --- | ---: | ---: | ---: | ---: |
| saturation-64 | public-recorded | 814.79 [797.17, 823.97] | 817.79 [753.15, 823.91] | 0.30 [-6.03, 2.46] | 2 |
| saturation-64 | public-acknowledged | 530.56 [529.09, 531.70] | 577.48 [574.82, 578.49] | 8.82 [8.22, 9.14] | 0 |
| saturation-64 | nanomsg | 425.76 [382.79, 441.76] | 444.82 [437.09, 449.56] | 5.13 [-1.06, 16.18] | 2 |

Delivery p50 (microseconds)

| Case | Profile | BASE median [min, max] | HEAD median [min, max] | Paired HEAD change % [min, max] | Worse pairs / 6 |
| --- | --- | ---: | ---: | ---: | ---: |
| saturation-64 | public-recorded | 1.79 [1.77, 1.88] | 1.79 [1.78, 1.92] | 0.82 [-5.01, 6.80] | 5 |
| saturation-64 | public-acknowledged | 14.62 [14.55, 14.65] | 13.23 [13.17, 13.31] | -9.55 [-10.12, -8.50] | 0 |
| saturation-64 | nanomsg | 6.25 [6.18, 6.62] | 6.18 [6.15, 6.21] | -1.40 [-6.56, 0.62] | 2 |

Delivery p99 (microseconds)

| Case | Profile | BASE median [min, max] | HEAD median [min, max] | Paired HEAD change % [min, max] | Worse pairs / 6 |
| --- | --- | ---: | ---: | ---: | ---: |
| saturation-64 | public-recorded | 8.62 [5.47, 14.92] | 7.42 [4.48, 9.72] | -18.01 [-43.87, -7.70] | 0 |
| saturation-64 | public-acknowledged | 33.87 [26.15, 35.25] | 32.71 [30.33, 34.34] | -5.14 [-8.15, 28.08] | 2 |
| saturation-64 | nanomsg | 29.19 [23.64, 832.42] | 33.44 [22.70, 647.76] | 3.67 [-96.01, 2,204.37] | 3 |

Processing acknowledgment p50 (microseconds)

| Case | Profile | BASE median [min, max] | HEAD median [min, max] | Paired HEAD change % [min, max] | Worse pairs / 6 |
| --- | --- | ---: | ---: | ---: | ---: |
| saturation-64 | public-acknowledged | 15.25 [15.18, 15.28] | 13.80 [13.74, 13.88] | -9.51 [-10.04, -8.53] | 0 |

Processing acknowledgment p99 (microseconds)

| Case | Profile | BASE median [min, max] | HEAD median [min, max] | Paired HEAD change % [min, max] | Worse pairs / 6 |
| --- | --- | ---: | ---: | ---: | ---: |
| saturation-64 | public-acknowledged | 34.76 [26.89, 35.90] | 33.38 [31.44, 34.99] | -4.93 [-7.84, 27.19] | 2 |

A throughput decrease or latency increase is a regression direction. Mixed-sign paired ranges show variation; these six pairs are not a confidence interval or an endurance test.

