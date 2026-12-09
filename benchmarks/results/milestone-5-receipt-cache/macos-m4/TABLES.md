# Step 5.2 Receipt-cache complete-cohort tables: macos-m4

This host cohort measured implementation `52cdfec7ec1be36ac7066b16c164d19c354e61f1`; final selected candidate is `52cdfec7ec1be36ac7066b16c164d19c354e61f1`. Each paired control below identifies its own exact baseline and framework version. Original collection/render commands independently reconstructed raw evidence. Every transferred archive then passed SHA256 verification against its original manifest before these tables were generated. No attempt or outlier is removed. Brackets are full observed ranges, not confidence intervals. Inputs, runs, hosts, layouts and workload families stay separate. Angaria records replay and optionally processing acknowledgments; nanomsg provides neither.

## macos-m4/before

Local native macOS ARM64; matched pre-cache runtime versus explicit64-byte receipt comparison

Planned attempts: **108**; complete-population metrics: **True**.

Historical one-input ID/send/status workload. Six runs per revision/profile/case; 16,384 measured + 4,096 warmup, H=8,192, K=8. BASE=0.5.2 (`1126c47c6b4182c29691ab61b6f4916e37efe9e8`), HEAD=0.5.2 (`52cdfec7ec1be36ac7066b16c164d19c354e61f1`). Each percentage is the median/full range of the six same-round HEAD/BASE changes; it is not the ratio of unpaired medians.

Completed throughput (K messages/s)

| Case | Profile | BASE median [min, max] | HEAD median [min, max] | Paired HEAD change % [min, max] | Worse pairs / 6 |
| --- | --- | ---: | ---: | ---: | ---: |
| saturation-1024 | public-recorded | 309.48 [261.22, 315.85] | 307.74 [282.21, 325.18] | 0.54 [-7.84, 8.03] | 3 |
| saturation-1024 | public-acknowledged | 285.30 [273.35, 295.65] | 275.33 [249.77, 312.22] | -5.34 [-11.67, 7.12] | 4 |
| saturation-1024 | nanomsg | 467.93 [406.86, 544.10] | 466.39 [404.11, 482.73] | -2.95 [-25.73, 18.65] | 4 |
| saturation-256 | public-recorded | 673.92 [643.24, 729.73] | 677.35 [640.13, 726.95] | 0.35 [-5.75, 7.75] | 3 |
| saturation-256 | public-acknowledged | 630.47 [564.69, 677.42] | 631.49 [598.52, 666.50] | 0.17 [-3.86, 11.95] | 3 |
| saturation-256 | nanomsg | 919.87 [738.55, 1,077.33] | 722.72 [682.16, 1,072.67] | -9.02 [-28.22, 15.46] | 5 |
| saturation-64 | public-recorded | 907.32 [812.90, 1,059.56] | 1,028.25 [813.87, 1,078.96] | 7.13 [-12.73, 28.40] | 2 |
| saturation-64 | public-acknowledged | 739.52 [628.85, 900.42] | 793.77 [698.41, 1,023.87] | 7.50 [-20.88, 62.82] | 2 |
| saturation-64 | nanomsg | 1,115.78 [891.02, 1,246.97] | 1,065.73 [819.00, 1,345.82] | -2.62 [-24.17, 37.59] | 3 |

Delivery p50 (microseconds)

| Case | Profile | BASE median [min, max] | HEAD median [min, max] | Paired HEAD change % [min, max] | Worse pairs / 6 |
| --- | --- | ---: | ---: | ---: | ---: |
| saturation-1024 | public-recorded | 3.00 [3.00, 3.00] | 3.00 [3.00, 3.00] | 0.00 [0.00, 0.00] | 0 |
| saturation-1024 | public-acknowledged | 11.00 [7.00, 13.00] | 10.00 [7.00, 13.00] | -7.69 [-46.15, 33.33] | 2 |
| saturation-1024 | nanomsg | 235.00 [210.00, 302.00] | 243.50 [236.00, 299.00] | 5.88 [-21.85, 42.38] | 5 |
| saturation-256 | public-recorded | 1.00 [1.00, 1.00] | 1.00 [1.00, 1.00] | 0.00 [0.00, 0.00] | 0 |
| saturation-256 | public-acknowledged | 8.00 [8.00, 9.00] | 8.00 [8.00, 8.00] | 0.00 [-11.11, 0.00] | 0 |
| saturation-256 | nanomsg | 3.00 [3.00, 4.00] | 4.00 [3.00, 5.00] | 16.67 [0.00, 66.67] | 3 |
| saturation-64 | public-recorded | 1.00 [1.00, 1.00] | 1.00 [1.00, 1.00] | 0.00 [0.00, 0.00] | 0 |
| saturation-64 | public-acknowledged | 5.00 [5.00, 6.00] | 5.00 [5.00, 6.00] | 0.00 [-16.67, 20.00] | 1 |
| saturation-64 | nanomsg | 2.50 [2.00, 3.00] | 2.00 [2.00, 4.00] | 0.00 [-33.33, 100.00] | 1 |

Delivery p99 (microseconds)

| Case | Profile | BASE median [min, max] | HEAD median [min, max] | Paired HEAD change % [min, max] | Worse pairs / 6 |
| --- | --- | ---: | ---: | ---: | ---: |
| saturation-1024 | public-recorded | 38.50 [31.00, 84.00] | 41.50 [34.00, 47.00] | 7.79 [-44.05, 10.00] | 4 |
| saturation-1024 | public-acknowledged | 106.00 [99.00, 126.00] | 108.50 [91.00, 118.00] | -2.70 [-11.30, 10.48] | 3 |
| saturation-1024 | nanomsg | 407.50 [284.00, 568.00] | 458.00 [379.00, 509.00] | -1.20 [-24.65, 79.23] | 2 |
| saturation-256 | public-recorded | 7.00 [5.00, 16.00] | 8.00 [6.00, 13.00] | 34.29 [-62.50, 85.71] | 4 |
| saturation-256 | public-acknowledged | 25.50 [14.00, 39.00] | 25.50 [17.00, 29.00] | -14.32 [-39.29, 85.71] | 2 |
| saturation-256 | nanomsg | 28.50 [14.00, 44.00] | 13.00 [9.00, 19.00] | -54.01 [-73.53, 35.71] | 1 |
| saturation-64 | public-recorded | 7.50 [6.00, 13.00] | 7.00 [6.00, 9.00] | -6.25 [-53.85, 50.00] | 1 |
| saturation-64 | public-acknowledged | 100.50 [26.00, 107.00] | 91.50 [7.00, 114.00] | -10.29 [-93.27, 288.46] | 2 |
| saturation-64 | nanomsg | 19.50 [16.00, 27.00] | 26.00 [15.00, 48.00] | 19.37 [-29.63, 152.63] | 3 |

Processing acknowledgment p50 (microseconds)

| Case | Profile | BASE median [min, max] | HEAD median [min, max] | Paired HEAD change % [min, max] | Worse pairs / 6 |
| --- | --- | ---: | ---: | ---: | ---: |
| saturation-1024 | public-acknowledged | 12.50 [9.00, 15.00] | 11.00 [9.00, 15.00] | -5.52 [-40.00, 40.00] | 3 |
| saturation-256 | public-acknowledged | 9.00 [8.00, 10.00] | 9.00 [9.00, 9.00] | 0.00 [-10.00, 12.50] | 1 |
| saturation-64 | public-acknowledged | 6.00 [5.00, 6.00] | 6.00 [5.00, 6.00] | 0.00 [0.00, 20.00] | 1 |

Processing acknowledgment p99 (microseconds)

| Case | Profile | BASE median [min, max] | HEAD median [min, max] | Paired HEAD change % [min, max] | Worse pairs / 6 |
| --- | --- | ---: | ---: | ---: | ---: |
| saturation-1024 | public-acknowledged | 107.00 [100.00, 128.00] | 110.00 [93.00, 120.00] | -2.65 [-10.34, 10.38] | 3 |
| saturation-256 | public-acknowledged | 26.50 [14.00, 39.00] | 26.00 [18.00, 30.00] | -13.75 [-37.93, 85.71] | 2 |
| saturation-64 | public-acknowledged | 100.50 [26.00, 107.00] | 91.50 [7.00, 114.00] | -10.29 [-93.27, 288.46] | 2 |

A throughput decrease or latency increase is a regression direction. Mixed-sign paired ranges show variation; these six pairs are not a confidence interval or an endurance test.

