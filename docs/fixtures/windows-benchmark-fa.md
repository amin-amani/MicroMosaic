# راهنمای اجرای محلی بنچمارک واقعی روی ویندوز (MM-020-B)

این راهنما فقط برای اجرای **محلی و خصوصی** است. هیچ فیکسچر، مرجع خصوصی یا خروجی اجرا
نباید به مخزن، CI یا بسته عمومی وارد شود. خروجی نهایی فقط از نوع ZIP است.

## ۰. پیش‌نیازها

- Windows 10/11 با PowerShell 5.1 یا جدیدتر
- Python 3.9 یا جدیدتر روی PATH (دستور `python --version` جواب بدهد)
- فایل‌های ورودی:
  - `pcb-fixtures-v1.rar` (آرشیو فیکسچر؛ پس از استخراج باید پوشه‌های `map\`،
    `macro-sample1\` و `macro-sample2\` موجود باشند)
  - `pcb-layout-reference-v1.private.json` (مرجع خصوصی؛ هش آن باید با
    `docs/fixtures/sources.json` بخواند)
  - باینری `pcb-localize-diag.exe` ساخته‌شده از `tools/localization_diag`
    (OpenCV 4.x با SIFT)، یا مسیر `OpenCVConfig.cmake` برای build داخل runner
- ابزار فقط تشخیصی است؛ مکان‌یابی مستقیم معادل جایگذاری نهایی یا stitching نیست.

## ۱. استخراج فیکسچر

```powershell
Expand-Archive -LiteralPath "C:\downloads\pcb-fixtures.zip" -DestinationPath "C:\data\"
# یا برای RAR از 7-Zip استفاده کنید:
& "C:\Program Files\7-Zip\7z.exe" x -o"C:\data\" "C:\downloads\pcb-fixtures-v1.rar"
```

ساختار مورد انتظار:

```
C:\data\pcb-fixtures-v1\map\map.jpg
C:\data\pcb-fixtures-v1\macro-sample1\*.jpg   (39 عکس)
C:\data\pcb-fixtures-v1\macro-sample2\*.jpg   (16 عکس)
```

## ۲. اجرا با باینری آماده (سریع‌ترین مسیر)

نکته: مسیرهای دارای فاصله باید داخل کوتیشن باشند — اسکریپت PowerShell خودش هر
پارامتر را جدا و quote شده به پایتون می‌دهد.

```powershell
cd C:\work\MicroMosaic
.\scripts\pcb_real_benchmark.ps1 `
  -Root "C:\data\pcb-fixtures-v1" `
  -Map "C:\data\pcb-fixtures-v1\map\map.jpg" `
  -Reference "C:\data\pcb-layout-reference-v1.private.json" `
  -Archive "C:\downloads\pcb-fixtures-v1.rar" `
  -Out "C:\results\mm020b" `
  -Diag "C:\work\pcb-diag\Release\pcb-localize-diag.exe"
```

## ۳. اجرا با build خودکار

اگر باینری آماده ندارید، به‌جای `-Diag` مسیر OpenCV را بدهید (runner خودش
`cmake -S tools\localization_diag -B <out>\build` را اجرا می‌کند؛ به cmake و
کامپایلر C++17 و OpenCV با SIFT نیاز است):

```powershell
.\scripts\pcb_real_benchmark.ps1 -Root "C:\data\pcb-fixtures-v1" `
  -Map "C:\data\pcb-fixtures-v1\map\map.jpg" `
  -Reference "C:\data\pcb-layout-reference-v1.private.json" `
  -Out "C:\results\mm020b" -OpenCVDir "C:\opencv\build\x64\vc16\lib"
```

## ۴. چه انتظاری داشته باشیم

- خروجی: پوشه `C:\results\mm020b\` به‌همراه بسته `C:\results\mm020b.zip`
  شامل فقط `summary.md`، `results.json`، `raw\*.json`، `matrix.csv` و `index.json`.
  لاگ‌ها، عکس‌ها و مسیرهای خصوصی وارد ZIP نمی‌شوند.
- ترتیب اجرا: اول `macro-sample2` (۱۶ عکس) سپس `macro-sample1` (۳۹ عکس)؛
  برای هر case یک اجرای اصلی به‌علاوه ۹ variant با تکرارهای seed 1 و 2.
- زمان تخمینی روی یک CPU: حدود ۱۰ دقیقه برای نمونه ۲ و ۲۵ تا ۴۰ دقیقه برای
  نمونه ۱ (با `--seeds ""` سریع‌تر ولی بدون ارزیابی پایداری می‌شود).
- اگر هش ورودی یا مرجع نخواند، runner **قبل از هر اجرایی** با پیام خطا متوقف
  می‌شود؛ پوشه خروجی ساخته نمی‌شود.
- کد خروج: ۰ موفق، هر عدد غیرصفر شکست (کنترل با `$LASTEXITCODE`).
- اگر `native_parity` برابر `False` باشد، اعداد آن جدول قابل استفاده برای
  تصمیم نیستند.

## ۵. نکات مهم

- هنگام اجرا هیچ تغییری در فایل‌های fixture یا مرجع مجاز نیست؛ runner تغییر
  ورودی‌ها را در وسط کار هم تشخیص می‌دهد.
- نتایج این اجرا خصوصی است؛ فقط خلاصه‌های غیرحاوی داده خصوصی (تعداد، نام‌ها،
  parity) برای گزارش وضعیت استفاده می‌شود.
- خطای اجرا (timeout، خطای subprocess) به معنای شکست مکان‌یابی نیست؛ در گزارش
  جدا ثبت می‌شود.
