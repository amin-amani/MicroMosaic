# DEVELOPMENT.md

وضعیت فنی پروژهٔ `pcb-mosaic`. این فایل باید با هر تغییر مهم به‌روز شود.
نسخهٔ مبنا (baseline): تگ `v0.1.0`، کامیت `65f80b5`.

## ۱. معماری فعلی

خط لوله در دو مرحله اجرا می‌شود: `analyze()` (مستقل از مقیاس و خروجی) و `produce()` (وابسته به مقیاس، ROI و حالت خروجی).

| فایل | مسئولیت |
|---|---|
| `src/common.hpp` | `Options`، ماتریس‌های affine (`Aff`)، `fitSimilarity`، خطاها (`UserError`, `MemoryLimitError`) |
| `src/core.hpp` | ساختارهای داخلی (`MacroInfo`, `PairResult`, `AlignResult`, `Placement`, `RenderCtx`) و رابط مراحل |
| `src/analysis.cpp` | بارگذاری (EXIF نادیده)، SIFT+CLAHE، تطبیق دوطرفه FLANN، RANSAC similarity، اعتبارسنجی جفت، جایابی ماکرو روی نقشه (۵ مقیاس) |
| `src/align.cpp` | تنظیم سراسری خطی، حذف یال‌های ناسازگار حلقه، انتخاب similarity/affine، اجماع گروه با نقشه، `buildPlacement` |
| `src/render.cpp` | بهرهٔ روشنایی، درز سخت، `renderRegion` (مشترک بین single/tiles/ROI)، `planOutput` (حافظه) |
| `src/pipeline.cpp` | `analyze`/`produce`/`run`، manifest، report.json، تصویر تشخیصی، `assembleFromManifest` |
| `src/diagnostics.cpp` | تشخیص تطبیق جفت‌ها (فقط‌خواندنی): `pair_diagnostics.json`، `pair_matrix.png`، `contact_sheet.jpg`، تصاویر نقاط متناظر؛ با `--pair-diagnostics` (فقط تحلیل، بدون رندر) |
| `src/group_consensus.cpp` | تشخیص اجماع بین‌گروهی (فقط‌خواندنی، MM-009): `group_consensus.json` با `--group-consensus-diagnostics`؛ هیچ تصمیم، گروه یا جایابی‌ای را تغییر نمی‌دهد |
| `src/group_bridging.cpp` | Experimental opt-in cross-group bridging (MM-014, section 4-f): changes placement only, with `--experimental-group-bridging` |
| `src/ocr.hpp`, `src/ocr.cpp` | Optional OCR (MM-016): text boxes, orientation, decoding, coordinate mapping, `ocr.json` (section 4-g) |
| `src/ocr_onnx.cpp`, `src/ocr_stub.cpp` | ONNX Runtime backend (`PCB_WITH_OCR=ON`) or the stub for builds without it |
| `src/main.cpp` | CLI و کدهای خروج (۰ موفق، ۲ ورودی، ۳ حافظه، ۱ داخلی) |
| `tests/test_main.cpp` | تست‌های CTest با دادهٔ مصنوعی |

## ۲. تصمیم‌های فنی

- **تطبیق:** SIFT روی نسخهٔ کوچک (long side=1600، 4000 ویژگی)، نسبت ۰٫۸ و تطبیق دوطرفه. رندر همیشه از فایل اصلی.
- **پذیرش جفت (حدهای ثابت، تنظیم‌شده روی یک مجموعه داده):** مقیاس ۰٫۷–۱٫۴۳، چرخش <۲۰°، inlier ≥۱۵، نسبت ≥۰٫۲، RMS ≤ ۲px کاری، هم‌پوشانی ≥۳٪، پراکندگی ≥۰٫۲ (یا ≥۰٫۰۶ با ۳۰ inlier)، رد در صورت وجود مدل دوم با ≥۷۵٪ inlierها (`ambiguous_repetitive_pattern`).
- **تنظیم سراسری:** حداقل‌مربعات خطی (similarity ۴ پارامتر، affine ۶ پارامتر)، لنگر = تصویر با بیشترین درجه، وزن هر یال ۱/تعداد نقاط. حذف یال حلقه‌ای با آستانهٔ `max(4px, 4×median)`؛ یال‌های پل فقط با آزمون‌های جفتی (`bridge_unverified`). affine فقط در `auto` با داده کافی/پراکنده، بهبود ≥۳۰٪ و ماتریس سالم.
- **نقشه:** جایابی هر ماکرو مستقل؛ اجماع در هر گروه؛ فقط گروه‌های قابل‌اعتماد رندر می‌شوند (≥۲ ماکروی هم‌نظر یا یک تطبیق قوی ≥۳۰ inlier). نقشه فقط جهت/موقعیت کلی را می‌دهد.
- **رندر:** برندهٔ هر پیکسل ماکروی «مرکزی‌تر» (فاصله تا لبه)، محو خطی نزدیک درز (`--blend-width`)، بهرهٔ per-channel در حوزهٔ لگاریتم، درز سخت در هم‌پوشانی‌های پرخطا یا بدون تطبیق تأییدشده.
- **`remap` به‌جای `warpAffine`:** مختصات مطلق بوم، تا کاشی/ROI/یک‌تکه پیکسل‌به‌پیکسل یکسان باشند (`warpAffine` به مبدأ بلوک وابسته بود و تا ۷ سطح اختلاف می‌داد).
- **حافظه:** `planOutput` پیش از تخصیص بوم: ۴۰ بایت/پیکسل + ۳٫۵× بزرگ‌ترین ماکرو + ۸۰MB بلوک + مصرف پایه؛ حد ابعاد 2^20 و `INT_MAX/12` پیکسل. `auto` به tiles می‌رود و وضوح را کم نمی‌کند؛ `single` قبل از تخصیص خطا می‌دهد.

## ۳. محدودیت‌های شناخته‌شده

1. جایابی مستقیم ماکرو روی نقشه ضعیف است (روی داده واقعی حدود ۴ از ۱۶).
2. برد سبز بافت کم دارد؛ SIFT روی ماسک سبز و ویاهای تکراری ضعیف است.
3. فقط similarity/affine؛ بدون homography، اعوجاج لنز و bundle adjustment غیرخطی.
4. یال پل تأیید حلقه‌ای ندارد.
5. حدها دستی‌اند.
6. ترکیب ساده است (بدون seam-finder گراف‌کات و multiband).
7. در حالت tiles هر کاشی ماکروها را دوباره دیکد می‌کند (بدون کش).
8. تست خودکار برای الگوی تکراری و عکس مایل وجود ندارد. (Repetitive patterns are now covered for experimental bridging only, section 4-f.)
9. هم‌پوشانی ماکروها با جفت‌های O(N²) مگر نقشه جفت‌های دور را حذف کند.

## ۴. نتایج baseline (`v0.1.0`)

**CTest: ۴ از ۴ پاس** در `v0.1.0` (حدود ۲۰ ثانیه)؛ در branch تشخیص ۸ از ۸ (چهار تست baseline و چهار تست `pair_diagnostics*`).

| تست | نتیجه |
|---|---|
| `unit_math` | پاس |
| `alignment_roi` | RMS هم‌ترازی نسبت به حقیقت 0.03px؛ زاویه 89.99°؛ خطای مرکز روی نقشه 0.37 پیکسل نقشه؛ NCC محتوا 0.947؛ آلفا درست؛ ROI برابر برش کامل (اختلاف 0)؛ ROI بدون نقشه معتبر خطا می‌دهد |
| `tiles_vs_single` | ۴۰ کاشی ۲۵۶px، اختلاف با PNG یک‌تکه 0 |
| `memory_limits` | `auto`→tiles بدون کاهش وضوح؛ `single` قبل از تخصیص خطا (شمارندهٔ رندر تغییر نکرد) |

**عکس‌های واقعی** (۱۶ ماکرو 2560×1184 + `complete_image.jpg` به‌عنوان نقشه؛ `20261213_224006.jpg` عکس کل برد است و ماکرو نیست؛ `--scale 0.5`):
- ۱۶ جفت پذیرفته از ۱۱۸، ۵ گروه، فقط گروه ۸تایی روی نقشه جایابی و رندر شد؛ خروجی 1979×1748 با پوشش حدود ۹۱٪؛ بقیه `placed:false`.
- افزایش `--work-size 2560 --max-features 10000` بهبودی نداد.
- کیفیت بصری درز و دقت هم‌ترازی روی داده واقعی اندازه‌گیری **نشده**؛ فقط آمار جفت‌ها و تصویر تشخیصی هست. این نتیجه پایهٔ مقایسهٔ تغییرات بعدی است.

## ۴-ب. تشخیص تطبیق جفت‌ها (branch `feature/pair-diagnostics`)

اجرا: `pcb-mosaic --map M --macros DIR --output OUT --pair-diagnostics`. تصاویر نقاط متناظر فقط برای حداکثر ۵ جفت ردشدهٔ امیدبخش (دارای مدل هندسی) نوشته می‌شوند. خطا در ساخت پوشه یا نوشتن هر تصویر/JSON با پیام `cannot ...` و کد خروج ۱ گزارش می‌شود و `pair_diagnostics.json` آخر از همه نوشته می‌شود (در صورت خطای گزارش‌شده هنگام نوشتن تصاویر، JSON جدید نوشته نمی‌شود؛ فایل‌های اجرای قبلی ممکن است باقی بمانند). الگوریتم و آستانه‌ها بدون تغییرند. تصمیم‌های `matchPair` (پذیرش، دلیل رد، inlier، RMS، ماتریس تبدیل و حالت RNG پس از هر فراخوانی) روی دادهٔ مصنوعی با `v0.1.0` یکسان بررسی شده‌اند؛ روی عکس‌های واقعی (۱۶ ماکرو + نقشه) نیز در بازبینی MM-004 اجرا و مقایسه شد: `report.json`، `mosaic.png` (پیکسل‌به‌پیکسل)، `diagnostic_map.png`، گروه‌ها، خروجی 1979×1748 و dump هر ۱۲۰ جفت (شامل حالت RNG) بین `main` (`099f5fb`)، feature اصلی و feature با پچ یکسان است.

نتیجه روی ۱۶ ماکرو واقعی (۱۲۰ جفت ممکن؛ ۱۱۸ بررسی‌شده و ۲ جفت با پیش‌فیلتر نقشه رد شده‌اند):

| علت | تعداد | میانهٔ inlier |
|---|---|---|
| accepted | 16 | 82.5 |
| rotation_out_of_range | 35 | 4 |
| scale_out_of_range | 34 | 4 |
| too_few_inliers | 26 | 6.5 |
| inliers_poorly_spread | 4 | 21.5 |
| low_inlier_ratio | 2 | 19.5 |
| skipped_by_map_prefilter (بررسی‌نشده) | 2 | 5 (اجرای تشخیصی: scale_out_of_range) |
| ransac_failed | 1 | - |
| ambiguous_repetitive_pattern / loop_inconsistent | 0 | - |

- از ۱۰۲ جفت ردشده، ۹۴ جفت ۳ تا ۱۴ inlier، دو جفت ۱۶ و پنج جفت ۱۹ تا ۲۵ inlier دارند. برای جفت `0-15` با دلیل `ransac_failed` مقدار inlier برابر `null` است و در هیچ بازهٔ عددی شمرده نمی‌شود. دو جفت `3-11` و `7-11` در مسیر عادی با `skipped_by_map_prefilter` بررسی نشده‌اند و جدا شمرده می‌شوند (۱۶ + ۱۰۲ + ۲ = ۱۲۰).
- ۷ جفت ردشده ۱۶ تا ۲۵ inlier دارند: ۵ جفت با ۱۹–۲۵ (7-14، 6-15، 11-12، 1-9، 9-10) و ۲ جفت با ۱۶ (9-12، 9-15). از این‌ها: 7-14 (۲۵ inlier، پراکندگی ۰٫۱۹۹۱ در برابر آستانهٔ ۰٫۲) و 11-12 (`low_inlier_ratio`، نسبت ۰٫۱۸) هم از نظر بصری و هم فتومتریک (NCC ‏۰٫۴۴ و ۰٫۵۵، هم‌سطح جفت‌های پذیرفته) پشتیبانی می‌شوند؛ 6-15 (پراکندگی ۸٫۶٪) نیز فتومتریک پشتیبانی می‌شود ولی خوشهٔ کوچک است و ناحیهٔ F5–F8/R75–R83 تکراری است؛ 9-10 و 1-9 پشتیبانی فتومتریک ندارند (z≈۱) و 9-10 به‌احتمال زیاد تطبیق غلط بین هدرهای هم‌شکل J1/J3 است. هیچ تصمیمی تغییر نکرده است.
- ۵ جفت ردشده با `too_few_inliers` (7-8، 8-9، 6-14، 7-15، 10-11؛ ۸ تا ۱۳ inlier) هم‌خوانی فتومتریک قوی با مدل خود دارند (NCC ‏۰٫۳۱–۰٫۵۸)؛ احتمالاً هم‌پوشانی‌های کم‌بافت واقعی‌اند که حد inlier ≥۱۵ رد می‌کند. بررسی بیشتر لازم است؛ آستانه تغییر نکرد.
- پیش‌فیلتر نقشه درست عمل کرد: هر دو جفت حذف‌شده در اجرای تشخیصی هم رد می‌شوند.
- فقط ۴ از ۱۶ ماکرو مستقیم روی نقشه جایابی شده‌اند (۱، ۳، ۷، ۱۱).

## 4-c. Disconnected groups (MM-007, archived MM-004 data)

Using zero-based image indices and only final accepted edges, the components in first-index order are:

| Group | Members | Direct map matches |
|---|---|---|
| G0 | 0, 1, 10 | 1 |
| G1 | 2–9 | 3, 7 |
| G2 | 11 | 11 |
| G3 | 12, 13 | none |
| G4 | 14, 15 | none |

Only G1 was placed in the recorded run. Direct localization is not the same as group placement. In `src/align.cpp` a successful fit needs two agreeing matches or one with at least 30 map inliers. G3/G4 have no anchors. For G0/G2 check `groups[].map_note` and `images[].map_inliers` in the original `report.json` before assigning an exact cause.

Of 102 rejected pairs, 17 are internal and 85 cross groups. Both skipped pairs cross groups. In particular 7-8 and 8-9 cannot extend coverage. Four rejected pairs between G1 and G4 (6-14, 6-15, 7-14, 7-15) merit independent verification against distinctive landmarks. The existing 14-15 match is accepted. These correlated observations are not proof; repeated components can produce false matches. Separately, 10-11 and 11-12 link only unplaced groups as hypotheses. No edge or threshold changed.

## 4-d. Overlap verification (MM-008, analysis only)

Zero-based indices; no photos or diagnostics in Git. The owner's original `report.json` was not available, so main 56c08bc was run on the 16 photos plus map (`--scale 0.5`); its `report.json` is byte-identical to the MM-004 baseline run. Decisions, thresholds and code are unchanged.

**G0 and G2.** Placement needs two agreeing map matches or one with at least 30 inliers (`src/align.cpp`). G0 (0, 1, 10) has one match, image 1 with 26 inliers; G2 (11) has one, image 11 with 18. Both are reported as `only one weak map match: not reliable`. The strong anchors are images 3 and 7 (57 and 65 inliers). Footprints drawn on the map and a macro-to-map photometric test show both weak matches are physically correct (NCC 0.232 and 0.236, strong anchors 0.222 and 0.295, best offset 0). The rule is conservative, not wrong here. G3 and G4 have no map match.

**G1/G4 candidates.** All four were rejected: 7-14 (25 inliers, spread 0.1991) and 6-15 (24, 0.086) by spread, 6-14 (11) and 7-15 (10) by inlier count.

- Loop 6-7, 7-14, 14-15, 15-6 closes within 10 px at the image corners (centre 4 px, rotation 0.01 deg, scale 1.0045) using the accepted edges 6-7 (119 inliers) and 14-15 (53). The four independent rejected models agree pairwise within 16-62 px at the corners.
- Bootstrap corner standard deviation: 3.1 px (7-14), 8.5 (6-15), 11.6 (6-14), 24.6 (7-15). Accepted 6-7 and 14-15 give 0.9 and 0.6.
- Checkerboard overlays show silkscreen continuing across seams in all four (`RSV_1..3`, `J8`, `C86`, `R77`, `R78`, `R80`, `R83`, `U15`). Each resistor has its own designator, so a one-pitch shift would break the labels.
- Photometric NCC at the model: 7-14 0.445, 6-15 0.368, 6-14 0.475, 7-15 0.58, comparable to accepted pairs (0.28-0.47). Local peak at offset 0.
- Classification: 7-14 geometrically supported (spread 0.0009 below the gate); 6-15 supported but narrow inlier cluster in the repetitive F5-F8/R75-R83 area, so alone insufficient; 6-14 and 7-15 consistent but weakly constrained. These are correlated observations, not a decision.

**9-10 (suspected false match).** It contradicts every independent check: the map chain (G1 via image 3, G0 via image 1) places image 10 about 277 map px (554 macro px) away from the direct model, while the two strong anchors disagree by at most 6 map px at the centre; the map chain predicts no overlap between 9 and 10; the other G0/G1 candidates 1-2 and 1-9 disagree with it by 463 and 657 px; photometric NCC is 0.033; checkerboard content is discontinuous except along the periodic EC200U pin row. The displacement is of the order of one J1-J3 header pitch (about 240 map px, +/-20, read off the map), which fits a repetitive-component false match. Conclusion: likely false match, not proven.

**Consensus simulation (offline, nothing promoted).** Among all cross-group rejected pairs with a model passing scale and rotation gates and at least 8 inliers, mutually agreeing candidates exist only for G1/G4. G0/G1 (1-2, 1-9, 9-10) and G1/G3 (9-12, 9-13) candidates disagree by 292-657 px at the image centre. Other single candidates (10-11, 11-12) cannot be cross-checked.

**Recommendation.** Safest next step is MM-009, diagnostics only: report per group pair whether independent rejected candidates agree (loop residual at the corners), changing no decision. Promotion, if ever wanted, should be a separate opt-in experiment with the spread gate unchanged, requiring at least two agreeing independent candidates that pass every other gate, a map-chain veto, and synthetic tests that include a repeated-pattern false match. Accepting single weak map matches (G0/G2) is riskier: one image cannot be cross-checked.

**Limits.** One dataset, one PCB side; the J1-J3 pitch is read from the map image; the agreement tolerance is not tuned and must not be tuned to this set.

## 4-e. Cross-group consensus diagnostics (MM-009)

Opt-in and observational: `pcb-mosaic --map M --macros DIR --output OUT --group-consensus-diagnostics` writes `OUT/group_consensus.json` and prints one line per group pair (analysis only, no rendering; combinable with `--pair-diagnostics`). Without the flag nothing changes. No pair is accepted, no group is connected or merged, and no threshold, placement or rendering behaviour is touched. Code: `src/group_consensus.cpp`, API in `src/pipeline.hpp` (`computeGroupConsensus`, `groupConsensusJson`, `writeGroupConsensus`).

**What it does.** Groups are the alignment components (`Session::align`). For every pair of groups joined by cross-group pairs it collects the *candidates*: rejected pairs of the pipeline that have a model, are not `scale_out_of_range` or `rotation_out_of_range`, and have at least 8 inliers. Pairs without a model, with implausible geometry, with fewer inliers or never examined are only counted. Each candidate implies the placement of the higher group in the frame of the lower one, `H = G[a] * T_ab * G[b]^-1` (mosaic px, about 1 macro px each).

- **Agreement.** Two candidates are compared by the largest displacement of the corners and centres of their higher-group images under the two `H`. Bins, as fractions of the reference length (median long side of the macros): `compatible` up to 0.03, `contradictory` above 0.10, `near` in between. These are labelling conventions, not acceptance thresholds, and are not tuned to a dataset.
- **Clusters.** Maximal sets of mutually compatible candidates (Bron-Kerbosch), best first.
- **Independence.** Inlier keypoints are retrieved by re-running `matchPair` for the candidate (deterministic, diagnostics only). Two candidates are `disjoint_images`, `shared_image_distinct_keypoints` or `shared_keypoints` (same keypoint within 1 px on a shared image); unavailable evidence is `unknown` and never counts as independent. A distinct keypoint on a shared image is still correlated through the same photograph; the JSON reports `shares_image` for this reason. `independent_support` is the largest set of mutually independent members of a cluster.
- **Status.** `single_candidate`, `consensus_independent` (cluster with independent support of at least 2, nothing contradicts it), `consensus_with_contradictions`, `consensus_dependent`, `contradictory`, `unresolved` (only near misses), `no_eligible_candidates`.
- **Repetition indicators.** Rival hypotheses, a second model with at least half the inliers, narrow inlier spread (below 0.2), shared keypoints, missing evidence. `none_detected` is not a guarantee.
- **Map check (MM-008).** Each group gets a map hypothesis: the pipeline's placement, or else its best direct match flagged `unplaced_direct_match`. Candidates farther than 0.10 of the reference length from the map-implied placement are `map_inconsistent`. The weak anchors make this bin coarse (the 9-10 case in MM-008 was 554 px).
- **Review priority** (`high`, `medium`, `low`) is a triage label for a future task, not a decision.

**Real data (16 photos plus map, one dataset).** Five group pairs have candidates:

| Groups | Candidates | Result |
|---|---|---|
| G1-G4 | 7-14, 6-15, 6-14, 7-15 | `consensus_independent`; 7-14 and 6-15 use disjoint images and differ by 16 px; 6-14 and 7-15 share 4-5 keypoints with them and differ from each other by 79 px (`near`); clusters {7-14, 6-15, 6-14} within 34 px and {7-14, 6-15, 7-15} within 65 px; review priority high; map check unavailable (G4 has no map match) |
| G0-G1 | 1-9, 9-10, 1-2 | `contradictory` (616-760 px apart); repetition risk elevated |
| G1-G3 | 9-12, 9-13 | `contradictory` (375 px; 5 shared keypoints) |
| G0-G2 | 10-11 | `single_candidate` |
| G2-G3 | 11-12 | `single_candidate` |

The other five group pairs have no eligible candidate. G1-G4 stays `consensus_independent` for compatible bins from 0.01 to 0.08 and contradiction bins from 0.06 to 0.15; G1-G3 turns `unresolved` at 0.15 (375 px is 14.6% of 2560); the map check of G0 pairs depends on the map bin because its anchors are weak. The computation adds about 2 s to a run. Normal `report.json`, `mosaic.png`, `diagnostic_map.png` and every `--pair-diagnostics` output are identical to the baseline. These results are observations, not evidence for accepting any pair.

**Limits.** One PCB side and one dataset; the bins and the 8-inlier floor are conventions; independence is only keypoint-level; a systematic repeated-pattern shift reproduced by independent pairs would still look like consensus, so promotion needs a separate opt-in task with a map veto and synthetic repeated-pattern tests.

## 4-f. Experimental cross-group bridging (MM-014)

Opt-in: `--experimental-group-bridging`. Without it the pipeline, outputs and diagnostics are unchanged (compared byte for byte with the base build on synthetic data). Code: `src/group_bridging.cpp`. Pairs, groups, thresholds (spread stays 0.2) and the global alignment are not modified; only the `Placement` is, so rendering still reads the original macros.

A bridge needs all of the following:

1. MM-009 status `consensus_independent` for the group pair.
2. Supporters only from the best cluster with reason `inliers_poorly_spread`, `too_few_inliers` or `low_inlier_ratio`; at least two using four different photos, one with 15 or more inliers.
3. No competing second model (at least max(8, half of the first), centre moved by more than 8 work px). This runs for every candidate, including pairs rejected before the pipeline's own ambiguity test.
4. One similarity fitted to all supporters (equal weight) with per-supporter RMS at most 0.01 of the reference length, scale 0.7 to 1.43 and rotation below 20 degrees.
5. Held-out content: 32 px work blocks of the moved images, away (16 px) from supporting inliers, are searched within 48 px in the placed images. A block agrees if NCC is at least 0.6 within 6 px of the prediction and no other peak comes within 0.05 (otherwise ambiguous). At least 8 agreeing blocks, at least half of the decided ones, and no image pair with 12 or more decided blocks below 25%.
6. Map: if both groups are already placed by the pipeline, the proposal must be within 0.10 of the reference length of the map placement; the smaller group is then realigned. A weak direct map match of an unplaced group is reported (`weak_not_used`) and never decides.

Attachment is one group per round, so later bridges are validated against earlier ones; chains are allowed and conflicting proposals for one group are all rejected. Bridged images have no accepted pair, so their overlaps are hard seams (single source).

**Limits.** All constants are untuned conventions verified on synthetic data only. No real-data result exists for MM-014: whether G1-G4 (MM-008) passes is unknown. In particular MM-008 measured whole-overlap NCC of only 0.28 to 0.58 for supported real pairs, so the 0.6 block threshold may reject a true bridge; 6-15 may show a second model in its repetitive area, which would leave no pair of disjoint photos. Content that repeats with a period beyond the 48 px search window is only caught by the surrounding distinctive blocks. A pair with very many inliers can leave no held-out block, which rejects the bridge. Bridging does not re-run the global adjustment.

## 4-g. OCR (MM-016)

**Design.** OCR runs in `main.cpp` after `run()` and only reads `RunResult` and the original macro files, so matching, alignment, bridging and rendering are untouched. Images are loaded with the same `loadColor` (EXIF ignored) as analysis and render, so coordinates agree. `mosaic_polygon = R.T[i] * polygon`, the same matrix as `transform_macro_to_output` in `report.json`; no placement is estimated from text.

**Flow.** Detection (input long side `--ocr-max-side`, default 2000, multiples of 32) -> DB threshold 0.3, box score 0.5, unclip 1.6 -> each box is cropped from the full-resolution macro in every plausible reading direction (2 for elongated boxes, 4 for near-square ones) -> the direction with the highest recognition confidence wins (ties within 0.02 prefer upright) -> results below 0.5 are dropped. The PP-OCR angle classifier is not used.

**Engine selection.** Synthetic comparison on 9 labels per image, heights 14/22/34 px, at 0/90/180/270/30 degrees (15 images, Python prototypes, not the C++ code):

| Candidate | Exact labels | Notes |
|---|---|---|
| Tesseract 5.3.4 (`--psm 11`, 4 right-angle rotations) | 64/135 | Easiest to deploy (apt, has a Persian package); 0/27 at 30 degrees; many false outputs. No separate detector or crop deskew was tried |
| PP-OCRv4 (rapidocr-onnxruntime 1.4.4) | 126/135 | Chosen. Needs ONNX Runtime and two model files |
| PP-OCRv4 via OpenCV 4.6 `cv::dnn` | not run | All models fail to load (`Clip` node) |
| EasyOCR and other PyTorch engines | not evaluated | Would add a Python/PyTorch runtime |

Cost of the choice: an extra pinned binary dependency (ONNX Runtime 1.17.3, MIT) and models (PP-OCRv4, Apache-2.0), x86_64 Linux only in the provided script, therefore opt-in at build time.

**Limits.** No real PCB photo was evaluated; the numbers say nothing about accuracy on silkscreen, glare or parts. Observed with the C++ code: `U3` read as `3` at 180 and 270 degrees, and one `J1` angle off by 7 degrees. Text that reads both ways (e.g. digits 6/9, `NOON`) can be reported upside down. Very small text may be lost when the macro is scaled down for detection. The recognition set includes Chinese characters, so clutter can yield non-Latin output. Persian was not evaluated. CI does not build or run the ONNX backend. Windows/MSVC not built.

**Tests.** `ocr_geometry`, `ocr_pipeline` (fake models: boxes, crops, orientation), `ocr_json` need no model. `ocr_models` uses the real models and is skipped unless built with OCR and `PCB_OCR_MODELS` is set. Measured on a 4000x1800 synthetic pair: about 1.7 s per image and 244 MB more peak memory.

### Optional real-photo OCR smoke test (MM-017)

Extract the fixture archive outside Git (for example, in `/tmp/pcb-fixtures`). Use a map and macros of the same board side. Build with OCR and fetch the models as described in [README.md](README.md#ocr-optional); install `openpyxl` in the Python environment used by the checker.

```bash
FIXTURES=/tmp/pcb-fixtures
./build-ocr/pcb-mosaic --map "$FIXTURES/map/map.jpg" \
  --macros "$FIXTURES/macro-sample2" --output build-ocr/fixture-ocr \
  --output-mode tiles --ocr --ocr-models ocr-deps/models
python3 tests/test_pcb_ocr.py "$FIXTURES/export_texts.xlsx" \
  build-ocr/fixture-ocr/ocr.json --min-matches 1
```

The checker compares unique, trimmed, case-insensitive OCR strings against column J of `Text / Designator / TopOverlay` rows. Comments and duplicate reads do not count. This is a board-wide vocabulary smoke check, not a precision, recall or localization test: the XLSX does not identify which labels are visible in each macro, and Altium coordinates are not image pixels. Calibrate the minimum on a verified real run before enabling a CI gate. Default CTest and CI remain fixture-free. Exit status: 0 = threshold met, 1 = fewer matches, 2 = usage or input error (unreadable files, unsupported schema, malformed text items, legacy `.xls`).

### Before/after regression comparison (MM-019)

`scripts/pcb_regression.py` (Python 3.9+, standard library only) answers: which images were lost or recovered, and what changed in coverage, fit and seam counts. It is a local diagnostic tool. It never builds, fetches or downloads anything and never changes the product. All paths below are fictitious; keep cases, outputs and results outside the repository.

**Offline comparison** of two existing native `report.json` files (no binary, images or network):

```bash
python3 scripts/pcb_regression.py compare \
  --baseline /data/runs/old/report.json --candidate /data/runs/new/report.json \
  --json-out /data/results/old-vs-new.json
```

`--json-out` must be a new file. Images are matched by name. Different map sizes, image sets or image sizes are rejected. Matching names and sizes do **not** prove identical data or settings.

**Case file** for running two local builds (paths are relative to the case file):

```json
{
  "version": 1,
  "case_id": "board-small",
  "map": "map.jpg",
  "macros": "macros",
  "settings": {"output_mode": "tiles", "max_memory_mb": 4096}
}
```

Allowed settings: `output_mode`, `model`, `scale`, `max_memory_mb`, `tile_size`, `tile_margin`, `work_size`, `max_features`, `blend_width`, `hard_seam_px`, `roi` (`[x, y, width, height]`) and `experimental_group_bridging`. Unknown keys are rejected. An omitted setting uses each binary's own default, so a changed default is part of what you measure.

**Same-binary sanity check** (run this first; any difference is run-to-run noise or a problem):

```bash
python3 scripts/pcb_regression.py run --case /data/cases/board-small/case.json \
  --baseline-bin /data/builds/new/pcb-mosaic --candidate-bin /data/builds/new/pcb-mosaic \
  --out /data/results/sanity-small
```

**Two-build run**, with the lost-placement gate and the optional human reference:

```bash
python3 scripts/pcb_regression.py run --case /data/cases/board-small/case.json \
  --baseline-bin /data/builds/v0.1.0/pcb-mosaic --candidate-bin /data/builds/new/pcb-mosaic \
  --out /data/results/small-v010-vs-new --fail-on-lost-placement \
  --reference /data/fixtures/layout.json --reference-case case-small
```

`--out` must not exist. Layout:

```text
OUT/run.json          status, failed stage, commands, exit codes, binary SHA-256, settings, input fingerprint
OUT/comparison.json   versioned result (deterministic for identical inputs and reports)
OUT/comparison.txt    the same result for reading
OUT/baseline/         stdout.log, stderr.log, output/ (native report and images)
OUT/candidate/        the same
```

`run.json`, the logs and the native reports contain local paths; treat the whole folder as private.

**Verdict and exit status.** `verdict.placement` is `unchanged`, `losses`, `recoveries` or `mixed`. `verdict.gate` is `off`, `passed` or `failed`. Exit 0 means a valid comparison, not an improvement. Exit 1 occurs only with `--fail-on-lost-placement`, when any previously placed image is now unplaced (even if the total is unchanged or higher); results are written first. Exit 2 means usage, input, execution or incomparable data. There are no quality thresholds and no baseline is updated.

Deltas are candidate minus baseline; coverage deltas are percentage points. `comparable` is `yes`, `caution` or `no`. A missing or not computed metric is `null` with a reason, never zero. Fewer seams or a lower RMS after losing images is not automatically better. `rms_affine_px` is a diagnostic fit, not necessarily the selected model. Equal placed counts do not prove equal placement, and **visual silkscreen review remains necessary**.

**Human layout reference** (`--reference` with `--reference-case`, optional, evaluation only; see the registry below). It is never passed to the product. The schema is `version` 1, `map.sha256`, `map_size`, and per case `rows` (image names, `null` for an empty slot) and `images[name]` with `sha256` and `center_map_px`. Names must equal the report's image names exactly. For each placed image, the center `((w-1)/2, (h-1)/2)` is mapped with `transform_macro_to_output` and then `map = map_origin + output / output_px_per_map_px`. Results:

- expected but unplaced images, recoveries and losses;
- median and maximum center deviation in map px and the worst names, with deltas over images placed by both builds;
- order violations for same-row pairs (x), different-row pairs (y), and immediate horizontal and vertical grid neighbors (never across a `null`). `reference_self_order` shows the same check on the reference centers.

In `run` mode the raw map and macro SHA-256 are verified before launch. In `compare` mode content identity is unverified and the reference is assumed to use the report map's raw pixel frame (the product ignores EXIF orientation). Metrics are `null` with a reason when `output_to_map` is not valid, or when the map's EXIF orientation leaves the frame ambiguous (2, 3, 4, a square map with 5 to 8, or an unreadable format such as WebP). Centers are approximate. Agreement does not prove correct placement, seam quality or text continuity, and an empty slot says nothing about board coverage.

**Owner procedure.** Download fixtures outside the checkout (below). Make one case folder per dataset (small and large) and run each separately, with its own `--out`: first the same-binary sanity check, then the two-build run, then inspect both mosaics visually. Use the same machine, OpenCV version and settings for both builds. Results can differ across machines, library versions and thread scheduling; the input check detects changes between stages, not every change made and undone during one.

### Direct localization benchmark (MM-020)

Opt-in diagnostics; the product, its defaults and its report are unchanged. `tools/localization_diag` includes `src/analysis.cpp`, so loading, preprocessing, SIFT, matching and the similarity fit are the product's code; only the multiscale loop is mirrored to record every attempt. Variant `native` calls the unmodified `analyzeMacro()`; the report states whether the traced `baseline` equals it. Results describe **direct map localization only**, not final placement.

Build and test (Linux; needs OpenCV 4):

```bash
cmake -S tools/localization_diag -B /tmp/pcb-diag -DCMAKE_BUILD_TYPE=Release
cmake --build /tmp/pcb-diag
PCB_LOCALIZE_DIAG=/tmp/pcb-diag/pcb-localize-diag python3 -m unittest discover -s tests -p "test_pcb_localization.py" -v
```

Synthetic example: the `Executable` tests in that file generate a textured map, 2x crops of it (known scale 0.5) and a blank image.

Real case (all paths fictitious; keep everything outside the repository):

```bash
python3 scripts/pcb_localization.py run --diag /tmp/pcb-diag/pcb-localize-diag \
  --map /data/fx/map/map.jpg --macros /data/fx/macro-sample2 --case-id sample2 \
  --reference /data/fx/layout.json --reference-case macro-sample2 \
  --native-report /data/runs/sample2/report.json --out /data/results/loc-sample2
python3 scripts/pcb_localization.py inventory --report /data/runs/sample2/report.json \
  --out /data/results/inventory-sample2.json
```

Windows (Visual Studio generator, OpenCV installed):

```powershell
cmake -S tools/localization_diag -B C:\work\pcb-diag -DOpenCV_DIR=C:\opencv\build
cmake --build C:\work\pcb-diag --config Release
python scripts\pcb_localization.py run --diag C:\work\pcb-diag\Release\pcb-localize-diag.exe --map C:\data\fx\map\map.jpg --macros C:\data\fx\macro-sample2 --reference C:\data\fx\layout.json --reference-case macro-sample2 --case-id sample2 --out C:\data\results\loc-sample2
```

Outputs: `results.json` (versioned), `summary.md` (aggregate, per-image matrix, anchors per group) and `raw/` (every attempt per scale; units are map px, unavailable values are `null`).

**Batch driver for both cases (MM-020-B).** `scripts/pcb_real_benchmark.py` (private, run outside the repository) verifies the reference digest against `docs/fixtures/sources.json`, checks the archive when `--archive` is given, validates map plus every macro image and both name sets against the reference *before* starting anything, then drives `pcb_localization.py run` for `macro-sample2` and `macro-sample1` (main run plus seed replicates, one thread), checks raw completeness, and packs only `summary.md`, `results.json`, `raw/*.json`, `matrix.csv` and `index.json` into `<out>.zip`; logs, images and absolute paths never enter the archive. A PowerShell wrapper (`scripts/pcb_real_benchmark.ps1`, exit-code controlled, handles paths with spaces) and a Persian step-by-step guide (`docs/fixtures/windows-benchmark-fa.md`) cover local Windows execution.

One-factor variants against `baseline` (ratio 0.85, spread gate 0.04, macro SIFT 2500, map SIFT 6000 on a map capped at 3000 px, CLAHE 2.0/8x8 on map and macros, similarity, RANSAC 4000/0.999): `macro_sift_unlimited`, `ratio_075`, `clahe_off`, `clahe_clip4` (CLAHE is already part of the baseline), `affine_full` (experimental, not native acceptance; rejects reflected models and anisotropy above 4, flags above 1.15), `ransac_budget` (40000 iterations with confidence 0.99999, changed together because the lower confidence ends early), `map_sift_unlimited`, `map_full_res`.

Notes:

- `map_note` is only the last failed gate over the scales, not a trace.
- Seeded diagnostic runs map seed `0` to a valid nonzero OpenCV RNG state while recording the requested seed as `0`. `--seeds` replicates every variant; seed `0` is repeatable and is useful for confirming that a run has a stable RANSAC state. Other seeds are also accepted directly.
- Direct localization pair matching may depend on processing order. Removing one image can change the inlier counts of others. Replicates help distinguish stable gains from run-to-run noise; treat only *stable gains* as candidates.
- Every diagnostic process has a default timeout of 300 seconds. Use `--timeout SECONDS` to override it for a particular environment; timeout values must be positive. A timeout is an execution failure and records the variant log path.
- The reference is used for hash checks and post-estimation evaluation only; the executable cannot receive it. Its centers may be derived from an earlier automated registration, so agreement is not independent ground truth.
- The group table applies only the count rule (2 anchors, or 1 with 30 inliers) to the groups of one report. It does not test consistency or predict placement.

### Staged localization recovery (MM-021)

Question: does ordered fallback (`baseline`, then `ratio_075` and/or `map_sift_unlimited`) recover direct localizations without overwriting baseline ones? Diagnostics only; production behavior is unchanged. All inputs and outputs are private and stay outside the repository.

**Replay** reuses the standalone runs of an MM-020 results ZIP. Nothing is executed, so it cannot show staged latency or the random-number state of a real fallback.

```bash
python3 scripts/pcb_staged_recovery.py replay --results /data/private/results.zip --results-sha256 <sha256> \
  --reference /data/private/layout.json --out /data/private/staged-replay
```

It fails closed on a wrong ZIP or reference digest, unsafe or duplicate members, a membership or digest difference from `index.json`, unexpected parameters, seeds, names or image digests, and counts that the raw data do not reproduce. A case whose traced baseline differs from `native` is ineligible. Image digests are those recorded at run time; image bytes are not rechecked.

**Live** runs the same seven strategies with `pcb-localize-diag --route` in one process each, one thread, main run plus seeds 1 and 2, and times the whole process including map preparation. Peak memory is reported on Linux only. Run Sample 2 first, then Sample 1, with the same executable:

```bash
python3 scripts/pcb_staged_recovery.py live --diag /tmp/pcb-diag/pcb-localize-diag \
  --map /data/fx/map/map.jpg --macros /data/fx/macro-sample2 --case-id sample2 \
  --reference /data/private/layout.json --reference-case macro-sample2 --out /data/private/staged-live-sample2
```

Rules: the first valid success wins; an invalid or errored stage excludes the image and is not retried; reference centers are read only after all decisions. Stable gain means a hit in the main run and every seed, with no baseline hit in any of them. Live output also lists where real staged execution differs from a replay of its own standalone controls. Direct localization does not reseed OpenCV's RNG, so a fallback can change the results of later images.

Flags in the reports (agreement within 25 map px, scale within 0.8 to 1.25 of the baseline median, reference distance over 50 or 100 px) were fixed before analysis. They are not acceptance thresholds.

### PCB fixture sources (MM-019)

Links, sizes and recorded hashes are in [docs/fixtures/sources.json](docs/fixtures/sources.json):

- [PCB fixtures, RAR archive](https://drive.google.com/file/d/1gFmYzSfbDmClC4fKx8dQM0f8F6Mdc_RQ/view)
- [PCB layout reference, JSON](https://drive.google.com/file/d/1EcyY8z4txhVJY11t_LCT8RAsnohn7nIC/view)

Download into a directory outside the checkout; never commit the datasets. With `curl`, taking the URLs from the registry (Linux):

```bash
FIXTURES=/tmp/pcb-fixtures
mkdir -p "$FIXTURES"
url() { python3 -c 'import json,sys; print(json.load(open("docs/fixtures/sources.json"))["sources"][sys.argv[1]]["download_url"])' "$1"; }
curl -fL "$(url pcb-layout-reference-v1)" -o "$FIXTURES/layout.json"
curl -fL "$(url pcb-fixtures-v1)" -o "$FIXTURES/fixtures.rar"
sha256sum "$FIXTURES/layout.json"                      # compare with sha256
head -c 4096 "$FIXTURES/fixtures.rar" | sha256sum      # compare with prefix_4096_sha256
```

The layout is for **evaluation only**: it is not pixel ground truth and must not be an input to the algorithm. The prefix hash does not validate the whole archive; full integrity is pending. CI runs no network tests against these links.

## ۵. اجرای تست‌ها

```bash
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build
ctest --test-dir build --output-on-failure      # همه
./build/pcb_tests alignment_roi                  # یک تست
```
تست‌ها داده مصنوعی خودشان را می‌سازند و به عکس واقعی یا دانلود نیاز ندارند.

### Regression tool tests (MM-019)

```bash
python3 -m unittest discover -s tests -p "test_pcb_regression.py" -v
```

Synthetic data and a fake executable only (POSIX; the runner tests are skipped elsewhere). CI job `regression-tool-test` fails on zero tests or any skip.

### CI jobs and local equivalents (MM-018)

All jobs run on `ubuntu-24.04` for pushes to `main` and `feature/**`, pull requests to `main`, and manual dispatch. Branch protection is not managed by the workflow: make new jobs required there if merges must depend on them.

| Job | Content | Extra dependencies |
|---|---|---|
| `aiflow-delivery` | AIFlow tool tests; merge-diff validation on pull requests | none |
| `build-test` | Release build with `PCB_WITH_OCR=OFF`, full CTest; `ocr_models` is **skipped** | OpenCV only |
| `ocr-build-test` | Release build with `PCB_WITH_OCR=ON`, full CTest with the pinned models, then a strict inference check | network: `scripts/fetch-ocr-deps.sh` |
| `ocr-checker-test` | CLI tests of `tests/test_pcb_ocr.py` on generated files | `openpyxl==3.1.5`, `et-xmlfile==2.0.0` |

```bash
# OCR job (Linux x86_64; also needs curl, ca-certificates, tar, unzip)
sh scripts/fetch-ocr-deps.sh ocr-deps
cmake -S . -B build-ocr -G Ninja -DCMAKE_BUILD_TYPE=Release -DPCB_BUILD_TESTS=ON \
  -DPCB_WITH_OCR=ON -DONNXRUNTIME_ROOT="$PWD/ocr-deps/onnxruntime"
cmake --build build-ocr --parallel 2
export PCB_OCR_MODELS="$PWD/ocr-deps/models"
ctest --test-dir build-ocr --output-on-failure --no-tests=error
set -o pipefail
./build-ocr/pcb_tests ocr_models | tee ocr-models.log
test "$(grep -c '^rotation ' ocr-models.log)" -eq 4

# checker job (in a virtual environment)
pip install openpyxl==3.1.5 et-xmlfile==2.0.0
python3 -m unittest discover -s tests -p "test_pcb_ocr_checker.py" -v
```

**Skip versus fail.** In CTest, `ocr_models` exit 77 means skipped; this is expected without OCR. The OCR job must never skip it: it runs the test directly (77 fails the step) and requires the four `rotation` lines, because `pcb_tests` exits 0 for an unknown test name. Changing that output means updating the guard.

**Troubleshooting.**

- Failure in "Fetch pinned OCR dependencies": download or SHA-256 problem (GitHub releases or PyPI), not a test result. Re-run once; if a checksum differs, investigate and do not bypass it.
- `SKIPPED: needs PCB_WITH_OCR=ON and PCB_OCR_MODELS`: stub build, or the variable is unset.
- `OCR model not found` or `cannot load OCR models`: check `det.onnx` and `rec.onnx` in `PCB_OCR_MODELS`.
- `libonnxruntime.so` not found: the build tree finds it through its RPATH; reconfigure if `ocr-deps` was moved.
- A `CHECK failed` in `ocr_models` is a real inference result (at least 3 of 4 labels per rotation).

The OCR job proves that the pinned models load and read rendered labels. It does not measure accuracy on PCB photos.

## ۶. برنامهٔ ادامهٔ توسعه (پیشنهادی؛ هر مورد یک feature branch)

1. جایابی گروه روی نقشه با موزاییک موقت به‌جای ماکروی تکی.
2. تطبیق مقاوم‌تر برای سطح کم‌بافت (ویژگی‌های یادگرفته‌شده یا تطبیق چگال).
3. homography/اعوجاج لنز و bundle adjustment غیرخطی.
4. تأیید یال‌های پل با پیش‌بینی مکانی.
5. seam-finder و multiband blending.
6. کش LRU کوچک برای حالت tiles.
7. تست الگوی تکراری و عکس مایل؛ ارزیابی کمی روی داده واقعی.
8. حدهای خودتطبیق به‌جای ثابت.

هر مورد پیش از شروع با کاربر تأیید می‌شود.
