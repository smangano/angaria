# Step 5.2 Reader/progress complete-cohort tables: macos-m4

This host cohort measured implementation `7e3b8baf60dd2520e19bdda3e039037cefde94c1`; final selected candidate is `7e3b8baf60dd2520e19bdda3e039037cefde94c1`. Each paired control below identifies its own exact baseline and framework version. Original collection/render commands independently reconstructed raw evidence. Every transferred archive then passed SHA256 verification against its original manifest before these tables were generated. No attempt or outlier is removed. Brackets are full observed ranges, not confidence intervals. Inputs, runs, hosts, layouts and workload families stay separate. Angaria records replay and optionally processing acknowledgments; nanomsg provides neither.

## macos-m4/before

Local native macOS ARM64; matched previous optimized head versus reader/progress operations

Planned attempts: **108**; complete-population metrics: **True**.

Historical one-input ID/send/status workload. Six runs per revision/profile/case; 16,384 measured + 4,096 warmup, H=8,192, K=8. BASE=0.5.2 (`84a0232ee78d0d36eb4b118a5164b16334c7c882`), HEAD=0.5.2 (`7e3b8baf60dd2520e19bdda3e039037cefde94c1`). Each percentage is the median/full range of the six same-round HEAD/BASE changes; it is not the ratio of unpaired medians.

Completed throughput (K messages/s)

| Case | Profile | BASE median [min, max] | HEAD median [min, max] | Paired HEAD change % [min, max] | Worse pairs / 6 |
| --- | --- | ---: | ---: | ---: | ---: |
| saturation-1024 | public-recorded | 308.58 [291.74, 325.07] | 303.14 [280.63, 319.93] | -0.85 [-10.42, 7.12] | 4 |
| saturation-1024 | public-acknowledged | 301.82 [293.06, 323.42] | 294.95 [283.75, 309.44] | -4.62 [-8.31, 5.59] | 4 |
| saturation-1024 | nanomsg | 441.36 [410.28, 559.03] | 400.29 [378.17, 501.27] | -13.37 [-26.23, 22.18] | 5 |
| saturation-256 | public-recorded | 694.14 [530.50, 789.40] | 658.31 [500.02, 804.36] | -5.61 [-9.61, 8.22] | 4 |
| saturation-256 | public-acknowledged | 593.73 [492.97, 624.46] | 609.96 [500.06, 682.50] | 6.78 [-4.25, 14.80] | 2 |
| saturation-256 | nanomsg | 688.83 [528.23, 860.87] | 696.61 [621.64, 1,086.54] | 10.40 [-10.80, 59.92] | 3 |
| saturation-64 | public-recorded | 1,058.04 [1,004.85, 1,099.60] | 1,050.34 [936.34, 1,130.79] | -1.81 [-8.36, 5.34] | 5 |
| saturation-64 | public-acknowledged | 899.93 [635.33, 935.53] | 938.07 [883.19, 988.60] | 1.95 [-1.98, 49.18] | 1 |
| saturation-64 | nanomsg | 808.43 [727.11, 1,507.41] | 827.53 [740.42, 952.89] | -3.89 [-38.31, 16.15] | 3 |

Delivery p50 (microseconds)

| Case | Profile | BASE median [min, max] | HEAD median [min, max] | Paired HEAD change % [min, max] | Worse pairs / 6 |
| --- | --- | ---: | ---: | ---: | ---: |
| saturation-1024 | public-recorded | 4.00 [3.00, 4.00] | 3.00 [3.00, 3.00] | -25.00 [-25.00, 0.00] | 0 |
| saturation-1024 | public-acknowledged | 15.50 [10.00, 17.00] | 9.50 [8.00, 13.00] | -30.51 [-43.75, -7.14] | 0 |
| saturation-1024 | nanomsg | 236.00 [223.00, 288.00] | 299.00 [215.00, 315.00] | 23.71 [-25.35, 33.33] | 5 |
| saturation-256 | public-recorded | 1.00 [1.00, 1.00] | 1.00 [1.00, 1.00] | 0.00 [0.00, 0.00] | 0 |
| saturation-256 | public-acknowledged | 9.00 [9.00, 11.00] | 8.00 [8.00, 9.00] | -11.11 [-18.18, -11.11] | 0 |
| saturation-256 | nanomsg | 5.00 [3.00, 5.00] | 5.00 [3.00, 5.00] | 0.00 [-40.00, 66.67] | 1 |
| saturation-64 | public-recorded | 1.00 [1.00, 1.00] | 1.00 [1.00, 1.00] | 0.00 [0.00, 0.00] | 0 |
| saturation-64 | public-acknowledged | 6.00 [6.00, 7.00] | 5.50 [5.00, 6.00] | -15.48 [-16.67, 0.00] | 0 |
| saturation-64 | nanomsg | 4.00 [2.00, 4.00] | 3.50 [2.00, 4.00] | 0.00 [-25.00, 0.00] | 0 |

Delivery p99 (microseconds)

| Case | Profile | BASE median [min, max] | HEAD median [min, max] | Paired HEAD change % [min, max] | Worse pairs / 6 |
| --- | --- | ---: | ---: | ---: | ---: |
| saturation-1024 | public-recorded | 29.00 [28.00, 45.00] | 30.50 [28.00, 67.00] | -1.72 [-33.33, 131.03] | 2 |
| saturation-1024 | public-acknowledged | 101.00 [89.00, 111.00] | 98.00 [92.00, 104.00] | -4.51 [-11.54, 10.64] | 2 |
| saturation-1024 | nanomsg | 496.50 [233.00, 582.00] | 542.00 [427.00, 591.00] | 10.60 [-18.56, 151.07] | 5 |
| saturation-256 | public-recorded | 6.50 [5.00, 30.00] | 23.00 [5.00, 57.00] | 95.00 [-14.81, 333.33] | 4 |
| saturation-256 | public-acknowledged | 31.50 [14.00, 119.00] | 33.00 [23.00, 109.00] | 28.89 [-68.07, 100.00] | 4 |
| saturation-256 | nanomsg | 19.00 [15.00, 27.00] | 20.50 [6.00, 47.00] | 6.30 [-66.67, 104.35] | 3 |
| saturation-64 | public-recorded | 6.00 [5.00, 7.00] | 6.00 [5.00, 8.00] | 7.14 [-16.67, 20.00] | 3 |
| saturation-64 | public-acknowledged | 28.50 [11.00, 110.00] | 29.00 [9.00, 32.00] | -1.27 [-91.82, 172.73] | 3 |
| saturation-64 | nanomsg | 17.50 [4.00, 22.00] | 18.00 [15.00, 19.00] | -2.63 [-18.18, 375.00] | 2 |

Processing acknowledgment p50 (microseconds)

| Case | Profile | BASE median [min, max] | HEAD median [min, max] | Paired HEAD change % [min, max] | Worse pairs / 6 |
| --- | --- | ---: | ---: | ---: | ---: |
| saturation-1024 | public-acknowledged | 17.00 [11.00, 18.00] | 11.00 [10.00, 15.00] | -23.96 [-38.89, -6.67] | 0 |
| saturation-256 | public-acknowledged | 10.00 [9.00, 11.00] | 8.00 [8.00, 10.00] | -11.11 [-20.00, -9.09] | 0 |
| saturation-64 | public-acknowledged | 6.50 [6.00, 7.00] | 6.00 [5.00, 6.00] | -14.29 [-16.67, 0.00] | 0 |

Processing acknowledgment p99 (microseconds)

| Case | Profile | BASE median [min, max] | HEAD median [min, max] | Paired HEAD change % [min, max] | Worse pairs / 6 |
| --- | --- | ---: | ---: | ---: | ---: |
| saturation-1024 | public-acknowledged | 102.00 [91.00, 113.00] | 100.00 [94.00, 106.00] | -3.48 [-10.48, 10.42] | 2 |
| saturation-256 | public-acknowledged | 32.00 [15.00, 119.00] | 33.50 [24.00, 109.00] | 27.63 [-67.23, 86.67] | 4 |
| saturation-64 | public-acknowledged | 29.50 [11.00, 110.00] | 29.50 [10.00, 32.00] | 0.11 [-90.91, 172.73] | 3 |

A throughput decrease or latency increase is a regression direction. Mixed-sign paired ranges show variation; these six pairs are not a confidence interval or an endurance test.

