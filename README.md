# pcb-mosaic

ابزار خط فرمان (C++17 / OpenCV 4 / CMake) که ماکروهای هم‌پوشان یک سمت برد مدار چاپی را به یک تصویر بزرگ و پرجزئیات تبدیل می‌کند.
عکس کوچک کل برد (نقشه) فقط برای جایابی، جهت‌گیری و انتخاب ROI استفاده می‌شود؛ هیچ پیکسلی از آن وارد خروجی نمی‌شود.
رندر نهایی همیشه مستقیماً از فایل‌های اصلی ماکرو انجام می‌شود.

## ساخت و اجرا با Docker (بدون نصب OpenCV روی میزبان)

ساختار ورودی: `input/map.jpg` و `input/macros/*.jpg`.

```bash
docker compose build

# 1) موزاییک کامل (خروجی: output/full/mosaic.png, report.json, diagnostic_map.png)
docker compose run --rm pcb-mosaic --map /data/input/map.jpg --macros /data/input/macros --output /data/output/full

# 2) فقط یک ROI (x,y,width,height در پیکسل‌های نقشه)
docker compose run --rm pcb-mosaic --map /data/input/map.jpg --macros /data/input/macros \
    --roi 600,900,700,500 --output /data/output/roi

# 3) خروجی کاشی‌بندی‌شده (tile_x*_y*.png + manifest.json)
docker compose run --rm pcb-mosaic --map /data/input/map.jpg --macros /data/input/macros \
    --output-mode tiles --tile-size 1024 --output /data/output/tiles

# محدودیت حافظه: auto در صورت نیاز به tiles می‌رود، single خطا می‌دهد
docker compose run --rm pcb-mosaic --map /data/input/map.jpg --macros /data/input/macros --max-memory-mb 2048 --output /data/output/limited
```

اجرای تست‌ها داخل Docker: `docker build --build-arg RUN_TESTS=1 -t pcb-mosaic .`

## ساخت مستقیم با CMake

نیازمند: g++ (C++17)، CMake ≥ 3.16، OpenCV 4 (با ماژول SIFT، یعنی ≥ 4.4).
```bash
sudo apt install build-essential cmake libopencv-dev
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release && cmake --build build -j
ctest --test-dir build --output-on-failure      # تست‌ها داده مصنوعی خودشان را می‌سازند
./build/pcb-mosaic --help
```

## گزینه‌ها

| گزینه | توضیح |
|---|---|
| `--map`, `--macros`, `--output` | نقشه، پوشهٔ ماکروها، پوشهٔ خروجی |
| `--roi x,y,w,h` | برش در مختصات پیکسلی نقشه؛ بدون آن کل محدودهٔ بازسازی‌شده |
| `--scale S` | پیکسل خروجی به ازای هر پیکسل ماکرو (میانه). پیش‌فرض ۱٫۰ یعنی وضوح اصلی ماکروها، نه نقشه |
| `--output-mode auto\|single\|tiles` | پیش‌فرض auto |
| `--max-memory-mb`, `--tile-size`, `--tile-margin` | سقف حافظه (پیش‌فرض ۴۰۹۶)، اندازهٔ کاشی (۱۰۲۴)، حاشیهٔ رندر اضافی (۱۶) |
| `--model auto\|similarity\|affine` | مدل هم‌ترازی سراسری |
| `--work-size`, `--max-features` | وضوح و تعداد ویژگی‌ها برای تشخیص (فقط تشخیص؛ رندر از اصل فایل است) |
| `--pair-diagnostics` | فقط تحلیل: `pair_diagnostics.json`، `pair_matrix.png`، `contact_sheet.jpg` و تصاویر نقاط متناظر برای حداکثر ۵ جفت ردشدهٔ امیدبخش (بدون رندر؛ خطای نوشتن = کد خروج ۱) |
| `--group-consensus-diagnostics` | فقط تحلیل: `group_consensus.json` که نشان می‌دهد جفت‌های ردشدهٔ بین گروه‌های هم‌ترازی‌شدهٔ مختلف، مستقل از هم یک جایگاه نسبی را تأیید می‌کنند یا نه. هیچ جفتی پذیرفته و هیچ گروهی وصل یا ادغام نمی‌شود؛ رندر ندارد. با `--pair-diagnostics` قابل‌ترکیب است |
| `--experimental-group-bridging` | **Experimental, off by default.** Places a disconnected group when independent rejected pairs agree and held-out image content confirms them (see below). Not combinable with the analysis-only diagnostics |
| `--ocr`, `--ocr-models DIR`, `--ocr-max-side N` | Optional text reading, writes `ocr.json` (see OCR below) |
| `--blend-width`, `--hard-seam-px` | عرض محو شدن درز؛ آستانهٔ انتخاب منبع واحد |

کد خروج: ۰ موفق، ۲ خطای ورودی/ROI غیرقابل‌اعتماد، ۳ سقف حافظه، ۱ خطای داخلی.

## Experimental group bridging

```bash
./build/pcb-mosaic --map input/map.jpg --macros input/macros --output output/bridged --experimental-group-bridging
```

A group is attached only if at least two rejected pairs using four different photos (one with 15 or more inliers) imply the same placement, nothing contradicts them, none has a competing second model, and image content away from their keypoints confirms the result. If two groups are both already placed through the map, the bridge must also agree with that placement. Otherwise the placement is left as it was. Accepted and rejected bridges are printed and written to `report.json` (`experimental_group_bridging`); seams of bridged images are hard seams. The checks have only been tested on synthetic data: inspect the new seams before relying on the result.

## OCR (optional)

`--ocr` reads text from every original macro (PP-OCRv4 on ONNX Runtime, CPU, offline at run time) and writes `ocr.json` next to the mosaic. The mosaic, report and other outputs are not changed. Without `--ocr` nothing differs, and the default build has no OCR dependency.

```bash
# Docker (x86_64; dependencies are downloaded and checksum-verified during the image build)
docker compose build --build-arg WITH_OCR=1

# CMake (Linux x86_64; needs curl and unzip)
sh scripts/fetch-ocr-deps.sh ocr-deps
cmake -S . -B build-ocr -DPCB_WITH_OCR=ON -DONNXRUNTIME_ROOT="$PWD/ocr-deps/onnxruntime"
cmake --build build-ocr -j
./build-ocr/pcb-mosaic --map input/map.jpg --macros input/macros --output output/ocr \
    --ocr --ocr-models ocr-deps/models
```

The model folder holds `det.onnx` and `rec.onnx`. It is taken from `--ocr-models`, else `PCB_OCR_MODELS`, else `/usr/local/share/pcb-mosaic/ocr`. Offline machines: run the fetch script elsewhere and copy the folder.

```json
{"text": "R125", "confidence": 0.97, "angle": 90.0, "polygon": [[x, y], "..."], "macro_id": 3,
 "mosaic_polygon": [[x, y], "..."], "mosaic_angle": 90.4, "inside_output": true}
```

`polygon` is in source-macro pixels (x right, y down), ordered top-left, top-right, bottom-right, bottom-left **of the text**. `angle` is the reading direction in degrees, clockwise on screen, in [0, 360). `mosaic_polygon` is in output pixels (the ROI output with `--roi`; global across tiles); it is `null` for a macro that was not placed. `macro_id` indexes the `images` list, which matches `report.json`. Text seen by two overlapping macros appears twice. Recognised text is not corrected. English letters and digits are the tested target; **Persian is not supported**.

## روش کار

1. **ویژگی‌ها:** SIFT روی نسخهٔ کوچک‌شده (با CLAHE). تطبیق دوطرفه با آزمون نسبت.
2. **جفت‌ها:** RANSAC با مدل similarity. جفت وقتی پذیرفته می‌شود که مقیاس/چرخش معقول، خطای بازفرافکنی، نسبت inlier، میزان هم‌پوشانی و **پراکندگی** inlierها (مساحت پوش محدب نسبت به ناحیهٔ هم‌پوشانی) قابل‌قبول باشد، و یک مدل دوم هم‌ارز وجود نداشته باشد (تشخیص الگوی تکراری: `ambiguous_repetitive_pattern`). تعداد inlier به‌تنهایی معیار نیست.
3. **نقشه:** هر ماکرو جداگانه روی نقشه جایابی می‌شود (SIFT چندمقیاسه؛ چرخش ۹۰° مشکلی ایجاد نمی‌کند). نقشه فقط جست‌وجوی همسایه را محدود می‌کند (وقتی هر دو ماکرو جایابی شده‌اند) و موقعیت/جهت کلی هر گروه را می‌دهد. اگر جایابی شکست بخورد، همهٔ جفت‌ها بررسی می‌شوند.
4. **تنظیم سراسری:** کمترین مربعات خطی روی همهٔ نقاط متناظر (similarity؛ affine فقط در حالت auto و فقط اگر داده کافی/پراکنده باشد، خطا حداقل ۳۰٪ کمتر شود و ماتریس‌ها سالم باشند). **سازگاری حلقه‌ها:** یال‌هایی که روی یک حلقه‌اند و باقیماندهٔ بزرگ دارند حذف می‌شوند (`loop_inconsistent`). یال‌های پل (بدون حلقه) فقط با آزمون‌های جفتی تأیید می‌شوند و در گزارش `bridge_unverified` هستند.
5. **قرارگیری:** برای هر گروه یک similarity ماکرو→نقشه با اجماع چند ماکرو برازش می‌شود. فقط گروه‌هایی که قابل‌اعتماد روی نقشه قرار گرفتند رندر می‌شوند؛ بقیه در گزارش `placed:false` هستند و به‌زور چسبانده نمی‌شوند. اگر هیچ گروهی روی نقشه نشست، فقط بزرگ‌ترین گروه (بدون ROI) رندر می‌شود و `--roi` با پیام خطا رد می‌شود.
6. **رندر:** هر پیکسل خروجی از ماکروی «مرکزی‌تر» می‌آید و فقط نزدیک درز (`--blend-width`) محو می‌شود. روشنایی با بهرهٔ per-channel از آمار هم‌پوشانی یکسان می‌شود. در هم‌پوشانی‌هایی که خطای هم‌ترازی از `--hard-seam-px` بیشتر است یا تطبیق تأییدشده ندارند، فقط یک منبع استفاده می‌شود و ناحیه در `hard_seams` گزارش می‌شود. نمونه‌برداری با مختصات مطلق انجام می‌شود، پس کاشی‌ها، ROI و حالت یک‌تکه پیکسل‌به‌پیکسل یکسان‌اند.
7. **حافظه:** پیش از تخصیص بوم، ابعاد، حدود کتابخانه (۲^۲۰ برای هر بعد، `INT_MAX/12` پیکسل) و برآورد اوج مصرف (۴۰ بایت/پیکسل + ماکروی بزرگ‌تر + ثابت‌ها) بررسی می‌شود. `auto` در صورت لزوم به tiles می‌رود (وضوح هرگز کم نمی‌شود)، `single` قبل از تخصیص خطا می‌دهد. در tiles هر کاشی فقط از ماکروهای هم‌پوشان رندر می‌شود و در هر لحظه یک فایل اصلی در حافظه است.

## خروجی‌ها

`mosaic.png` (BGRA، بخش‌های بدون پوشش شفاف) یا `tile_x*_y*.png` + `manifest.json` (عرض/ارتفاع کل، اندازهٔ کاشی، `output_to_map`، و برای هر کاشی `file,x,y,width,height`)،
`diagnostic_map.png` (جداگانه از خروجی: خط نازک = تطبیق مستقیم با نقشه، خط ضخیم = جایگاه نهایی، زرد = ROI) و `report.json` (جفت‌های پذیرفته/ردشده با دلیل، خطاها، گروه‌ها، ماکروهای جایابی‌نشده، پوشش، مقیاس، حالت خروجی و دلیل، درزهای سخت).
نگاشت خروجی→نقشه: `map = origin + (x,y)/output_px_per_map_px`.

## محدودیت‌ها

- **الگوهای تکراری** (آرایهٔ via/پد، کانکتورهای هم‌شکل، نواحی بدون بافت): ممکن است جفت درست رد شود (`ambiguous_repetitive_pattern`, `inliers_poorly_spread`) و برد به چند گروه بشکند. تطبیق غلط روی یال پل قابل تشخیص نیست؛ پیش از اتکا به نتیجه `diagnostic_map.png` را ببینید.
- **قطعات بلند** (کانکتور، خازن، سلف): در عکس تقریباً عمودی دچار اختلاف دید می‌شوند. مدل سراسری یک تبدیل صلب/آفین است، پس این نواحی دوتایی نمی‌شوند ولی درز سخت دارند (`hard_seams`)؛ ارتفاع قطعه در عکس‌های مجاور یکسان هم‌تراز نمی‌شود.
- **عکس‌های مایل:** homography/اعوجاج لنز مدل نمی‌شود؛ خطای باقیمانده در لبه‌ها بالا می‌رود و جفت‌ها ممکن است با `high_reprojection_error` رد شوند. عکس‌ها باید تقریباً عمود باشند و کمتر از ۲۰° اختلاف چرخش داشته باشند.
- جایابی روی نقشه به بافت مشترک بین نقشه و ماکرو نیاز دارد؛ نقشهٔ کم‌وضوح یا ماکروی بسیار نزدیک (فقط بدنهٔ سبز) ممکن است جایابی نشود.
- `EXIF orientation` عمداً نادیده گرفته می‌شود تا مختصات تحلیل و رندر یکی باشد؛ جهت نهایی از نقشه می‌آید.
- پیچیدگی تطبیق O(N²) است مگر نقشه جفت‌های دور را حذف کند.
- در حالت tiles هر کاشی فایل‌های لازم را دوباره دیکد می‌کند (حافظه کم، زمان بیشتر).
