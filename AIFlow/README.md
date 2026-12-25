# AIFlow برای MicroMosaic

## CLI ویندوز بدون نصب Python

از اجرای موفق **Windows executables** در GitHub Actions، بستهٔ `micromosaic-aiflow-windows-x64` را دانلود و استخراج کن. در PowerShell، `./aiflow-install.exe C:/path/to/MicroMosaic` را اجرا کن تا CLI در checkout موجود نصب شود. سپس از ریشهٔ مخزن `./AIFlow/bin/aiflow.exe status` یا `./AIFlow/bin/aiflow.exe validate ../MicroMosaic-MM-023.zip` را اجرا کن. برای فرمان‌های وابسته به مخزن، Git باید در `PATH` باشد. نصب‌کننده EXE موجود را بازنویسی نمی‌کند؛ برای ارتقا آن را پس از بررسی دستی جایگزین کن.

این EXE جایگزین CLI پایتون است، نه wrapper تحویل هدایت‌شدهٔ پایین؛ آن wrapper همچنان Bash و Python می‌خواهد. تست‌های CI فقط روی Ubuntu هستند؛ job ویندوز فقط بسته‌بندی می‌کند.

پوشه AIFlow را کنار AGENTS.md بگذار. از ریشه پروژه با Git 2.31+ و Python 3.9+ اجرا کن. `check-update` و ارتباط با ریموت آنلاین به شبکه نیاز دارند.

برای ZIPهای بعدی پس از بررسی منبع و پچ، از ریشه پروژه اجرا کن:

```bash
bash AIFlow/bin/deliver ~/Downloads/MicroMosaic-MM-014.zip
```

این ابزار Bash لینوکس قبل از تأیید به `main` می‌رود و آن را از `origin` به‌روز می‌کند. ZIP باید `base_branch` برابر `main` و `recommended_branch` جدید داشته باشد. پاسخ `yes` مجوز ساخت شاخه، اعمال پچ، کامیت و پوش است. در صورت خطا `git status` را بررسی کن؛ بازگردانی خودکار ندارد. بعد از پوش PR بساز و CI را بررسی کن.

```bash
python3 AIFlow/bin/aiflow version
python3 AIFlow/bin/aiflow check-update
python3 AIFlow/bin/aiflow validate ../MM-012.zip
python3 AIFlow/bin/aiflow check-patch ../changes.patch
python3 AIFlow/bin/aiflow status
python3 AIFlow/bin/aiflow context
python3 AIFlow/bin/aiflow export
python3 AIFlow/bin/aiflow export --full
python3 AIFlow/bin/aiflow verify
```

- `version`: نسخه پایه Starter و الگوی شناسه پروژه را به‌صورت محلی نشان می‌دهد؛ این نسخه، نسخه محصول MicroMosaic نیست.
- `check-update`: نسخه پایه را با آخرین انتشار پایدار Starter در GitHub مقایسه می‌کند، نه با `main`. چیزی نصب یا آپلود نمی‌کند. ابزارهای اختصاصی را دستی تطبیق بده و از جایگزینی با به‌روزرسان عمومی خودداری کن.
- `validate` و `check-patch`: بسته یا پچ را نسبت به HEAD بررسی می‌کنند؛ تغییری اعمال نمی‌کنند. ابتدا از تمیز بودن ریپو و تطابق نسخه پایه مطمئن شو.
- status: وضعیت محلی و آخرین یادداشت.
- context: یک فایل متنی برای شروع سریع چت. مسیر خروجی موقت چاپ می‌شود؛ برای نگهداری آن را کپی کن.
- export: فایل ZIP شامل زمینه و مستندات، بدون سورس. برای توسعه، فایل‌های مرتبط را جداگانه بده یا از حالت کامل استفاده کن.
- export --full: علاوه بر مستندات، همه تاریخچه و شاخه‌های Git و تغییرات فایل‌های ردیابی‌شده را هم می‌دهد. سورس جدیدِ untracked اضافه نمی‌شود. قبل از ارسال، تاریخچه، تغییرات و یادداشت‌ها را از نظر اطلاعات حساس بررسی کن. هیچ آپلودی خودکار نیست.
- verify: اجرای CTest روی build موجود؛ ابتدا طبق AGENTS.md پروژه را دوباره بساز.

## چرخه کار
۱. فایل خروجی را در چت بده و بگو «AI_CONTEXT.md را بخوان و resume کن». برای تغییر موضوع، شناسه تسک را مشخص کن.
۲. قبل از تعویض مدل بگو «handoff». این‌ها پیام چت‌اند نه دستورات ترمینال.
۳. ایجنت باید تغییرات و هر دو فایل HANDOFF.md و TASKS.md را در یک پچ تحویل دهد. پس از بررسی، خودت پچ را اعمال و کامیت کن.
۴. تا پیش از ادغام، تسک آماده در وضعیت `Review` است. بررسی‌های لازم را قبل از ادغام انجام بده. ادغام تأییدشده در `main` به معنی `Done` است؛ ثبت آن در پچ بعدی انجام می‌شود.
