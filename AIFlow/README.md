# AIFlow برای MicroMosaic

## CLI ویندوز بدون نصب Python

اگر اجرای **Windows executables** در GitHub Actions موفق بوده و Artifact `micromosaic-aiflow-windows-x64` در دسترس است، آن را دانلود و استخراج کن. در PowerShell، `./aiflow-install.exe C:/path/to/MicroMosaic` را اجرا کن تا CLI در checkout موجود نصب شود. برای فرمان‌های وابسته به مخزن، Git باید در `PATH` باشد. نصب‌کننده EXE موجود را بازنویسی نمی‌کند.

برای تحویل جدید، ZIP را بیرون checkout نگه دار. فقط اگر EXE از نسخه‌ای ساخته شده که در `--help` فرمان `preflight` را نشان می‌دهد، از آن استفاده کن؛ در غیر این صورت CLI پایتون مخزن را اجرا کن:

```powershell
./AIFlow/bin/aiflow.exe --help
./AIFlow/bin/aiflow.exe preflight ../MM-025.zip
py -3 AIFlow/bin/aiflow preflight ../MM-025.zip
```

این EXE جایگزین CLI پایتون است، نه wrapper تحویل هدایت‌شدهٔ پایین؛ آن wrapper همچنان Bash و Python می‌خواهد. تست‌های CI فقط روی Ubuntu هستند؛ job ویندوز فقط بسته‌بندی می‌کند.

پوشه AIFlow را کنار AGENTS.md بگذار. از ریشه پروژه با Git 2.31+ و Python 3.9+ اجرا کن. `check-update` و ارتباط با ریموت آنلاین به شبکه نیاز دارند.

برای ZIPهای بعدی پس از بررسی منبع و پچ، از ریشه پروژه اجرا کن:

```bash
bash AIFlow/bin/deliver ~/Downloads/MM-025.zip
```

این wrapper برای انتشار است، نه اعتبارسنجی محلی. ابتدا `origin/main` را fetch می‌کند، بسته را روی همان SHA بررسی می‌کند و امکان fast-forward و موجود نبودن شاخهٔ مقصد را می‌سنجد. فقط بعد از پاسخ صریح `yes` به `main` می‌رود و برای به‌روزرسانی `main`، ساخت شاخه، اعمال پچ، کامیت و پوش اقدام می‌کند. در صورت خطا `git status` را بررسی کن؛ بازگردانی خودکار ندارد.

```bash
python3 AIFlow/bin/aiflow version
python3 AIFlow/bin/aiflow check-update
python3 AIFlow/bin/aiflow preflight ../MM-025.zip
python3 AIFlow/bin/aiflow check-patch ../changes.patch
python3 AIFlow/bin/aiflow status
python3 AIFlow/bin/aiflow context
python3 AIFlow/bin/aiflow export
python3 AIFlow/bin/aiflow verify
```

- `version`: نسخه پایه Starter و الگوی شناسه پروژه را به‌صورت محلی نشان می‌دهد؛ این نسخه، نسخه محصول MicroMosaic نیست.
- `check-update`: نسخه پایه را با آخرین انتشار پایدار Starter در GitHub مقایسه می‌کند، نه با `main`. چیزی نصب یا آپلود نمی‌کند. ابزارهای اختصاصی را دستی تطبیق بده و از جایگزینی با به‌روزرسان عمومی خودداری کن.
- `preflight`: برای ZIP جدید؛ checkout تمیز (از جمله بدون فایل untracked)، `base_commit` منطبق با `HEAD`، `base_branch: main` و `recommended_branch` معتبر لازم است. شاخهٔ فعال لازم نیست `main` باشد.
- `validate`: فقط برای سازگاری با ZIPهای قدیمی؛ نسبت به `HEAD` بررسی می‌کند، فیلدهای شاخه در صورت وجود چک می‌شوند و تمیزی checkout شرط نیست. `check-patch` پچ خام را نسبت به `HEAD` می‌سنجد. این فرمان‌ها پچ را در پوشهٔ کاری اعمال نمی‌کنند.
- status: وضعیت محلی و آخرین یادداشت.
- context: یک فایل متنی برای شروع سریع چت. مسیر خروجی موقت چاپ می‌شود؛ برای نگهداری آن را کپی کن.
- `export`: ZIP زمینه و مستندات، بدون سورس یا تاریخچهٔ Git. گزینهٔ `--full` بازنشسته شده و رد می‌شود.
- verify: اجرای CTest روی build موجود؛ ابتدا طبق AGENTS.md پروژه را دوباره بساز.

## چرخه کار
۱. فایل خروجی را در چت بده و بگو «AI_CONTEXT.md را بخوان و resume کن». برای تغییر موضوع، شناسه تسک را مشخص کن.
۲. قبل از تعویض مدل بگو «handoff». این‌ها پیام چت‌اند نه دستورات ترمینال.
۳. ایجنت باید تغییرات و هر دو فایل HANDOFF.md و TASKS.md را در یک پچ تحویل دهد. پس از بررسی، خودت پچ را اعمال و کامیت کن.
۴. تا پیش از ادغام، تسک آماده در وضعیت `Review` است. بررسی‌های لازم را قبل از ادغام انجام بده. ادغام تأییدشده در `main` به معنی `Done` است؛ ثبت آن در پچ بعدی انجام می‌شود.
