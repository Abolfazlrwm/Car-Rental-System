/**
 * ============================================================
 *  I18n — English / Persian string table (implementation)
 * ============================================================
 *  One lookup rule: the key IS the English literal. The FA column
 *  mirrors it line-for-line, so FA output only ever swaps text,
 *  never flow control. ASCII digits and dates stay ASCII on
 *  purpose — numeric columns keep aligning in every terminal.
 * ============================================================
 */
#include "I18n.h"

#include <cctype>
#include <filesystem>
#include <fstream>
#include <string>
#include <unordered_map>

namespace i18n
{
namespace
{

struct Pair
{
    const char *en;
    const char *fa;
};

/* The interaction layer, screen by screen (mainApp.cpp render
 * order + the facade's income report). Keys must match the code
 * byte-for-byte, including leading spaces and \n. */
const Pair kTable[] = {
    {"        Console edition | C++17 | hand-built "
     "data structures\n\n",
     "        نسخهٔ کنسولی | C++17 | "
     "ساختمان‌داده‌های "
     "دست‌ساز\n\n"},
    {"  Please enter a whole number.\n", "  لطفاً یک عدد صحیح وارد "
                                         "کنید.\n"},
    {"  Please enter a number.\n", "  لطفاً یک عدد وارد کنید.\n"},
    {"  Invalid date - use YYYY-MM-DD (e.g. "
     "2026-11-09).\n",
     "  تاریخ نامعتبر است — از "
     "قالب YYYY-MM-DD استفاده کنید "
     "(مثلاً 2026-11-09).\n"},
    {"  Choice must be between ", "  انتخاب باید بین "},
    {" and ", " تا "},
    {"NAME", "نام"},
    {"BRAND", "برند"},
    {"PRICE/DAY", "قیمت/روز"},
    {"STATUS", "وضعیت"},
    {"QUEUE", "صف"},
    {"AVAILABLE", "آزاد"},
    {"MAINTENANCE", "تعمیرات"},
    {"RENTED", "اجاره‌شده"},
    {" booking(s)", " رزرو"},
    {"\n  The fleet is empty. Ask the manager to add "
     "cars.\n",
     "\n  ناوگان خالی است. از مدیر "
     "بخواهید خودرو اضافه کند.\n"},
    {"  FLEET (", "  ناوگان ("},
    {" cars", " خودرو"},
    {", sorted by name", "، مرتب بر اساس نام"},
    {", insertion order", "، ترتیب افزودن"},
    {"  [series #", "  [سری #"},
    {"\n  You have no reservations yet.\n", "\n  هنوز رزروی ندارید.\n"},
    {"\n  YOUR RESERVATIONS\n", "\n  رزروهای من\n"},
    {" day(s))", " روز)"},
    {" day(s))\n", " روز)\n"},
    {"\n  You are not waiting for any car.\n", "\n  در صف انتظار خودرویی "
                                               "نیستید.\n"},
    {"\n  YOUR WAITLIST\n", "\n  صف انتظار من\n"},
    {"  wish #", "  درخواست #"},
    {"  We auto-book you the moment a wished range "
     "frees up.\n",
     "  به‌محض آزادشدن بازهٔ "
     "موردنظر، خودکار برایتان "
     "رزرو می‌کنیم.\n"},
    {"\n--- Customer Registration ---\n", "\n--- ثبت‌نام مشتری ---\n"},
    {"  Username: ", "  نام کاربری: "},
    {"  Password (min 4 chars): ", "  رمز عبور (حداقل 4 نویسه): "},
    {"  Account created. You can log in now.\n", "  حساب ساخته شد. حالا "
                                                 "می‌توانید وارد شوید.\n"},
    {"  Username already taken.\n", "  این نام کاربری قبلاً "
                                    "گرفته شده است.\n"},
    {"  Password must be at least 4 characters.\n", "  رمز عبور باید حداقل 4 "
                                                    "نویسه باشد.\n"},
    {"\n--- Login ---\n", "\n--- ورود ---\n"},
    {"  Password: ", "  رمز عبور: "},
    {"  Welcome, ", "  خوش آمدید، "},
    {"Customer", "مشتری"},
    {"Staff", "کارمند"},
    {"Manager", "مدیر"},
    {"  This account is blocked. Contact the manager.\n", "  این حساب مسدود شده است. با"
                                                          " مدیر تماس بگیرید.\n"},
    {"  Wrong password. 3 failed attempts block the "
     "account!\n",
     "  رمز عبور اشتباه است. 3 "
     "ورود ناموفق حساب را مسدود "
     "می‌کند!\n"},
    {"  No such user.\n", "  چنین کاربری وجود ندارد.\n"},
    {"  Estimate: ", "  برآورد: "},
    {" day(s) x ", " روز × "},
    {"\n  Pay on delivery about ", "\n  پرداخت هنگام تحویل حدود "},
    {" — late fees are never discounted.\n", " — جریمهٔ دیرکرد هرگز "
                                             "تخفیف نمی‌گیرد.\n"},
    {"\n===== LOYALTY CARD | ", "\n===== کارت وفاداری | "},
    {"\n  Rank: ", "\n  رتبه: "},
    {"Bronze", "برنزی"},
    {"Silver", "نقره‌ای"},
    {"Gold", "طلایی"},
    {"Platinum", "پلاتینیوم"},
    {"  You hold the top rank of the program.\n", "  بالاترین رتبهٔ برنامه را "
                                                  "در اختیار دارید.\n"},
    {" points to ", " امتیاز مانده تا "},
    {"  Points available  : ", "  امتیازِ موجود     : "},
    {"\n  Lifetime points   : ", "\n  امتیاز کل برنامه  : "},
    {"\n  Completed rentals : ", "\n  اجاره‌های تکمیل‌شده: "},
    {"\n  Earning rate      : x", "\n  نرخ کسب امتیاز    : x"},
    {" - 1 point per 10.00 spent, credited on return\n "
     " Redemption        : 10 points = 1.00 off your "
     "bill (min 50, steps of 10)\n",
     " - به‌ازای هر 10.00 هزینه، 1 "
     "امتیاز؛ در زمان بازگشت "
     "اعمال می‌شود\n  بازخرید       "
     "     : 10 امتیاز = 1.00 تخفیف قبض "
     "(حداقل 50، گام‌های 10)\n"},
    {"\n===== CUSTOMER MENU | ", "\n===== منوی مشتری | "},
    {" | balance due: ", " | بدهی: "},
    {"  Choice: ", "  انتخاب: "},
    {"  Car name: ", "  نام خودرو: "},
    {"\n  FOUND:\n", "\n  یافت شد:\n"},
    {"  No car named \"", "  خودرویی به نام «"},
    {"\".\n", "» یافت نشد.\n"},
    {"  Not a series id.\n", "  شناسهٔ سری نامعتبر است.\n"},
    {"  Cancel a whole series? enter its #id (empty = "
     "stay): ",
     "  لغو کل سری؟ شناسهٔ # آن را "
     "وارد کنید (خالی = ماندن): "},
    {" upcoming booking(s) cancelled.\n", " رزرو پیش‌رو لغو شد.\n"},
    {"  Start date (YYYY-MM-DD): ", "  تاریخ شروع (YYYY-MM-DD): "},
    {"  End date   (YYYY-MM-DD): ", "  تاریخ پایان (YYYY-MM-DD): "},
    {"  Repeat: 0 none, 1 weekly, 2 biweekly, 3 "
     "monthly: ",
     "  تکرار: 0 هیچ، 1 هفتگی، 2 "
     "دوهفتگی، 3 ماهانه: "},
    {"  Reservation confirmed! Pay on delivery.\n", "  رزرو تأیید شد! پرداخت "
                                                    "هنگام تحویل.\n"},
    {"  Reservation failed: ", "  خطای رزرو: "},
    {"  Tip: join the waitlist (option 6) and we book "
     "you\n       automatically when the range frees "
     "up.\n",
     "  راهنما: به صف انتظار "
     "بپیوندید (گزینهٔ 6) تا "
     "به‌محض آزادشدن\n       بازه، "
     "خودکار رزرو شوید.\n"},
    {"  Choice must be between 0 and 3.\n", "  انتخاب باید بین 0 و 3 باشد.\n"},
    {"  Book it how many times (2-8): ", "  چند بار رزرو شود (2-8): "},
    {" booked: ", " رزرو شد: "},
    {"weekly", "هفتگی"},
    {"biweekly", "دوهفتگی"},
    {"monthly", "ماهانه"},
    {" x ", " × "},
    {" on ", " برای «"},
    {"    pickup ", "    دریافت "},
    {"  Estimate per pickup: ", "  برآورد هر دریافت: "},
    {" after ", " پس از "},
    {"\n  Series total about ", "\n  جمع کل سری حدود "},
    {" (late fees are never discounted).\n", " (جریمهٔ دیرکرد هرگز تخفیف "
                                             "نمی‌گیرد).\n"},
    {"  The whole series is cancelled at once from\n   "
     "    My reservations (option 3) — just give its"
     " #id.\n",
     "  کل سری یک‌جا از رزروهای "
     "من (گزینهٔ 3) لغو می‌شود —\n "
     "      فقط شناسهٔ # آن را "
     "بدهید.\n"},
    {"  Series booking failed: ", "  خطای رزرو سری: "},
    {"  Desired start (YYYY-MM-DD): ", "  شروع موردنظر (YYYY-MM-DD): "},
    {"  Desired end   (YYYY-MM-DD): ", "  پایان موردنظر (YYYY-MM-DD): "},
    {"  No car is free for ", "  هیچ خودرویی آزاد نیست در "
                              "بازهٔ "},
    {"\n  FREE FOR ", "\n  آزاد برای "},
    {" car(s))\n", " خودرو)\n"},
    {"  Tip: join a car's waitlist (option 6) to be\n  "
     "     auto-booked when a window opens up.\n",
     "  راهنما: به صف انتظار "
     "خودرو بپیوندید (گزینهٔ 6) "
     "تا\n       هنگام آزادشدن بازه،"
     " خودکار رزرو شوید.\n"},
    {"  You are on the waitlist for \"", "  در صف انتظار «"},
    {"\". We book you automatically when it frees up.\n",
     "» قرار گرفتید؛ به‌محض "
     "آزادشدن خودکار رزرو "
     "می‌شوید.\n"},
    {"  Waitlist failed: ", "  خطای صف انتظار: "},
    {"  Car to leave (empty = stay): ", "  خودروی خروج از صف (خالی = "
                                        "ماندن): "},
    {"  You left the waitlist of \"", "  از صف انتظار «"},
    {"  Extra days: ", "  روزهای اضافه: "},
    {"  Rental extended by ", "  اجاره تمدید شد به اندازهٔ"
                              " "},
    {" day(s). Extra charges apply at return.\n", " روز. هزینهٔ اضافه هنگام "
                                                  "بازگشت اعمال می‌شود.\n"},
    {"  Renewal failed: ", "  خطای تمدید: "},
    {"  Your balance is clear. Nothing to pay.\n", "  قبض شما تسویه است. چیزی "
                                                   "برای پرداخت نیست.\n"},
    {"  Receipt: paid ", "  رسید: پرداخت شد "},
    {". Thank you!\n", ". سپاسگزاریم!\n"},
    {"\n--- REDEEM LOYALTY POINTS ---\n", "\n--- بازخرید امتیاز وفاداری "
                                          "---\n"},
    {"  Points available: ", "  امتیاز موجود: "},
    {"  |  bill due: ", "  |  بدهی قبض: "},
    {"  Your bill is clear - points are redeemed "
     "against a bill,\n       so come back after your "
     "next rental.\n",
     "  قبض شما تسویه است — "
     "امتیاز فقط به قبض تعلق "
     "می‌گیرد؛\n       بعد از "
     "اجارهٔ بعدی برگردید.\n"},
    {"  Points to redeem (min 50, steps of 10): ", "  امتیاز برای بازخرید "
                                                   "(حداقل 50، گام‌های 10): "},
    {"  Credit of ", "  اعتبار "},
    {" applied. Bill now: ", " اعمال شد. قبض الان: "},
    {", points left: ", "، امتیاز باقی‌مانده: "},
    {"  Redemption failed: ", "  خطای بازخرید: "},
    {"  Logged out.\n", "  از حساب خارج شدید.\n"},
    {"\n--- CHANGE A BOOKING ---\n", "\n--- تغییر یک رزرو ---\n"},
    {"  Move a single booking (1) or a whole series "
     "(2): ",
     "  جابه‌جایی یک رزرو (1) یا "
     "کل سری (2): "},
    {"  Booking #id: ", "  شناسهٔ رزرو: "},
    {"  Not a booking id.\n", "  شناسهٔ رزرو نامعتبر است.\n"},
    {"  New start (YYYY-MM-DD): ", "  شروع جدید (YYYY-MM-DD): "},
    {"  New end   (YYYY-MM-DD): ", "  پایان جدید (YYYY-MM-DD): "},
    {"  Booking #", "  رزرو #"},
    {" moved to ", " جابه‌جا شد به "},
    {"  Move failed: ", "  خطای جابه‌جایی: "},
    {"  Series #id: ", "  شناسهٔ سری: "},
    {"  New date for the next pickup (YYYY-MM-DD): ", "  تاریخ جدید دریافت بعدی "
                                                      "(YYYY-MM-DD): "},
    {"  Series #", "  سری #"},
    {" upcoming booking(s) moved - reminders follow "
     "the new dates.\n",
     " رزرو پیش‌رو جابه‌جا شد —"
     " یادآورها از تاریخ جدید "
     "پیروی می‌کنند.\n"},
    {"  Choose 1 (single booking) or 2 (series).\n", "  1 (تک رزرو) یا 2 (سری) را "
                                                     "انتخاب کنید.\n"},
    {"\n===== STAFF MENU | ", "\n===== منوی کارمند | "},
    {"  Car handed over. Drive safe!\n", "  خودرو تحویل شد. رانندگی "
                                         "ایمن!\n"},
    {"  Delivery failed: ", "  خطای تحویل: "},
    {"  Actual return date (YYYY-MM-DD): ", "  تاریخ واقعی بازگشت "
                                            "(YYYY-MM-DD): "},
    {"  Return processed and invoiced.\n", "  بازگشت ثبت و صورت‌حساب "
                                           "صادر شد.\n"},
    {"  Discount applied: ", "  تخفیف اعمال‌شده: "},
    {"  Rank up! ", "  ارتقای رتبه! "},
    {" - the new multiplier applies from the next "
     "rental.\n",
     " — ضریب جدید از اجارهٔ "
     "بعدی اعمال می‌شود.\n"},
    {"  Return failed: ", "  خطای بازگشت: "},
    {"  Date (YYYY-MM-DD): ", "  تاریخ (YYYY-MM-DD): "},
    {"  Description: ", "  توضیحات: "},
    {"  Cost: ", "  هزینه: "},
    {"  Car moved to MAINTENANCE. Log saved.\n", "  خودرو به تعمیرات رفت. در "
                                                 "سابقه ثبت شد.\n"},
    {"  Failed: ", "  خطا: "},
    {"  Failed: car not found or not in maintenance.\n", "  خطا: خودرو یافت نشد یا در "
                                                         "تعمیرات نیست.\n"},
    {"  Maintenance finished; car is back in service.\n", "  تعمیرات پایان یافت؛ "
                                                          "خودرو به ناوگان برگشت.\n"},
    {"  No maintenance recorded for this car.\n", "  برای این خودرو تعمیری ثبت"
                                                  " نشده است.\n"},
    {"\n  MAINTENANCE LOG | ", "\n  سابقهٔ تعمیرات | "},
    {" | cost ", " | هزینه "},
    {"  Booked ", "  رزرو شد برای "},
    {" from the waitlist.\n", " از صف انتظار.\n"},
    {"  Serve failed: ", "  خطای سرویس صف: "},
    {"\n  FLEET STATISTICS\n", "\n  آمار ناوگان\n"},
    {"Fleet size", "تعداد ناوگان"},
    {"Available", "آزاد"},
    {"Reserved", "رزروشده"},
    {"Rented", "اجاره‌شده"},
    {"Under maintenance", "در تعمیرات"},
    {"Active bookings", "رزروهای فعال"},
    {"Fleet utilization", "بهره‌وری ناوگان"},
    {"Gross income", "درآمد ناخالص"},
    {"Maintenance spend", "هزینهٔ تعمیرات"},
    {"NET revenue", "درآمد خالص"},
    {"Top earner", "بیشترین درآمد"},
    {" car(s)", " خودرو"},
    {"\n===== FLEET ANALYTICS | ", "\n===== تحلیل ناوگان | "},
    {"Fleet composition", "ترکیب ناوگان"},
    {"Fleet by daily-rate bucket", "ناوگان بر اساس بازهٔ قیمت "
                                   "روزانه"},
    {"Active bookings per car", "رزروهای فعال به‌ازای هر "
                                "خودرو"},
    {"Waitlist depth per car", "عمق صف انتظار هر خودرو"},
    {"Upcoming pickups", "دریافت‌های پیش‌رو"},
    {"   (no live bookings)\n", "   (رزرو فعالی نیست)\n"},
    {"   (nobody is waiting)\n", "   (کسی در صف نیست)\n"},
    {"   (nothing scheduled)\n", "   (چیزی برنامه‌ریزی نشده)\n"},
    {"today", "امروز"},
    {"tomorrow", "فردا"},
    {"in ", "تا "},
    {" days", " روز دیگر"},
    {" booking(s) past their end date — chase up the"
     " returns.\n",
     " رزرو از تاریخ پایان گذشته "
     "— پیگیری بازگشت‌ها.\n"},
    {" customer(s) on a waitlist — serving one after"
     " every return.\n",
     " مشتری در صف انتظار — بعد "
     "از هر بازگشت یکی سرویس "
     "می‌شود.\n"},
    {" live booking(s) fleet-wide.\n", " رزرو فعال در کل ناوگان.\n"},
    {"  The audit trail is empty.\n", "  ردپای حسابرسی خالی است.\n"},
    {"\n  AUDIT TRAIL — newest ", "\n  ردپای حسابرسی — "
                                  "جدیدترین "},
    {" of ", " از "},
    {" entry(ies)\n", " رکورد\n"},
    {"\n===== LOYALTY PROGRAM OVERVIEW =====\n", "\n===== نمای برنامهٔ وفاداری "
                                                 "=====\n"},
    {"\n  No customers are enrolled yet.\n", "\n  هنوز مشتری‌ای عضو نشده "
                                             "است.\n"},
    {"\n  Members per rank\n", "\n  اعضا به‌ازای هر رتبه\n"},
    {"\n  Total members      : ", "\n  جمع اعضا           : "},
    {"\n  Outstanding points : ", "\n  امتیاز نزد اعضا    : "},
    {"\n  Potential credits  : ", "\n  اعتبار قابل بازخرید: "},
    {"\n  Top member         : ", "\n  عضو برتر           : "},
    {" lifetime points)\n", " امتیاز کل)\n"},
    {"\n  Recent rank-ups\n", "\n  ارتقاهای اخیر\n"},
    {"   none yet\n", "   هنوز ندارد\n"},
    {"\n===== MONTHLY REPORT | ", "\n===== گزارش ماهانه | "},
    {"\n  No rentals were completed in ", "\n  اجاره‌ای در "},
    {".\n", " تکمیل نشد.\n"},
    {"\n  Rentals completed : ", "\n  اجاره‌های تکمیل‌شده: "},
    {"\n  Revenue booked    : ", "\n  درآمد ثبت‌شده      : "},
    {"   (discounts given: ", "   (تخفیف‌ها: "},
    {" | late fees: ", " | جریمهٔ دیرکرد: "},
    {"\n  Distinct customers: ", "\n  مشتریان متمایز     : "},
    {"Revenue by car", "درآمد به‌ازای هر خودرو"},
    {" rental(s), ", " اجاره، "},
    {"Returns per day", "بازگشت‌ها در هر روز"},
    {" return(s))\n", " بازگشت)\n"},
    {"\n  Busiest day: ", "\n  شلوغ‌ترین روز: "},
    {"\n===== MANAGER MENU | ", "\n===== منوی مدیر | "},
    {"  Brand: ", "  برند: "},
    {"  Price per day: ", "  قیمت روزانه: "},
    {"  Car added to the fleet.\n", "  خودرو به ناوگان اضافه شد.\n"},
    {"  A car with this name already exists.\n", "  خودرویی با این نام از قبل "
                                                 "وجود دارد.\n"},
    {"  Keyword (name or brand): ", "  کلیدواژه (نام یا برند): "},
    {"  Nothing matches \"", "  چیزی هم‌خوان با «"},
    {"\n  MATCHES (", "\n  هم‌خوان‌ها ("},
    {"  Reports written:\n", "  گزارش‌ها نوشته شد:\n"},
    {"  Could not write the report files.\n", "  نوشتن فایل‌های گزارش "
                                              "ممکن نشد.\n"},
    {"  Username to block: ", "  نام کاربری برای "
                              "مسدودسازی: "},
    {"  User \"", "  کاربر «"},
    {"\" blocked.\n", "» مسدود شد.\n"},
    {"  Username to unblock: ", "  نام کاربری برای رفع "
                                "مسدودی: "},
    {"\" unblocked.\n", "» مسدودی برداشته شد.\n"},
    {"  New username: ", "  نام کاربری جدید: "},
    {"  Role (Staff / Manager): ", "  نقش (Staff / Manager): "},
    {" account created.\n", " ساخته شد.\n"},
    {"  Failed: check username is new, password >= 4 "
     "chars, role is Staff or Manager.\n",
     "  خطا: نام کاربری باید "
     "جدید، رمز حداقل 4 نویسه و "
     "نقش Staff یا Manager باشد.\n"},
    {"  Guided demo: the fleet lives in memory — "
     "nothing to save.\n",
     "  دموی راهنمادار: ناوگان در"
     " حافظه است — چیزی برای "
     "ذخیره نیست.\n"},
    {"  Data saved to ./data\n", "  داده‌ها در ./data ذخیره شد\n"},
    {"  Could not write data files.\n", "  نوشتن فایل‌های داده ممکن"
                                        " نشد.\n"},
    {"  Demo fleet kept in memory. Logged out.\n", "  ناوگان دمو در حافظه ماند. "
                                                   "از حساب خارج شدید.\n"},
    {"  Data saved. Logged out.\n", "  داده‌ها ذخیره شد. از حساب"
                                    " خارج شدید.\n"},
    {"  Demo fleet kept in memory. Goodbye!\n", "  ناوگان دمو در حافظه ماند. "
                                                "خداحافظ!\n"},
    {"  Data saved. Goodbye!\n", "  داده‌ها ذخیره شد. "
                                 "خداحافظ!\n"},
    {"  Year (e.g. 2026): ", "  سال (مثلاً 2026): "},
    {"  Month (1-12): ", "  ماه (1-12): "},
    {"  Saved to ", "  ذخیره شد در "},
    {"  Could not write ", "  نوشتن ممکن نشد برای "},
    {"  Guided demo fleet: fresh, in-memory — ./data"
     " is untouched.\n",
     "  ناوگان دموی راهنمادار: "
     "تازه و در حافظه — ./data "
     "دست‌نخورده.\n"},
    {"  Loaded saved state from ./data\n", "  وضعیت ذخیره‌شده از ./data "
                                           "بارگذاری شد\n"},
    {"  First run: demo fleet + accounts seeded.\n",
     "  اجرای اول: ناوگان و "
     "حساب‌های دمو ساخته شدند.\n"},
    {"    manager  -> admin / manager123\n    staff    "
     "-> sara / staff123\n    customer -> ali  / "
     "customer123\n",
     "    مدیر    -> admin / manager123\n    "
     "کارمند  -> sara / staff123\n    مشتری "
     "  -> ali  / customer123\n"},
    {"\n===== MAIN MENU =====\n", "\n===== منوی اصلی =====\n"},
    {"  1. Register (customer)\n  2. Login\n  3. Exit\n",
     "  1. ثبت‌نام (مشتری)\n  2. ورود\n"
     "  3. خروج\n"},
    {"  Goodbye!\n", "  خداحافظ!\n"},
    {"\n===== PICKUP REMINDERS | next ", "\n===== یادآور دریافت‌ها | "},
    {" days =====\n", " روز آینده =====\n"},
    {"  Review or cancel them in My reservations.\n", "  بازبینی یا لغو در "
                                                      "«رزروهای من».\n"},
    {"\n  ----------------- INCOME REPORT "
     "-----------------\n",
     "\n  ----------------- گزارش درآمد "
     "-----------------\n"},
    {"\n  Driving licenses - expired or expiring within 30 days:\n",
     "\n  گواهینامه‌ها — منقضی یا در آستانهٔ ۳۰ روز:\n"},
    {"    none.\n", "    هیچ.\n"},
    {"EXPIRED", "منقضی"},
    {"expires in ", "تا انقضا "},
    {" day(s)", " روز"},
    {"  Record/update expiry for username (blank = done): ",
     "  ثبت انقضا برای نام کاربری (خالی = پایان): "},
    {"  Expiry date (YYYY-MM-DD): ", "  تاریخ انقضا (YYYY-MM-DD): "},
    {"  Not a valid date.\n", "  تاریخ نامعتبر است.\n"},
    {"  License expiry recorded for ", "  انقضای گواهینامه ثبت شد برای "},
    {"\n  Fleet service status - most urgent first:\n",
     "\n  وضعیت سرویس ناوگان — فوری‌ترین اول:\n"},
    {"    no odometer readings recorded yet.\n", "    هنوز کارکردی ثبت نشده است.\n"},
    {"OVERDUE by ", "معوق به اندازهٔ "},
    {" km", " کیلومتر"},
    {"due in ", "تا سرویس "},
    {"  Car name to update (blank = done): ", "  نام خودرو برای ثبت کارکرد (خالی = پایان): "},
    {"  New odometer reading (km): ", "  کارکرد جدید (کیلومتر): "},
    {"  Mark serviced now? (y/n): ", "  سرویس ثبت شود؟ (y/n): "},
    {"  Odometer updated.\n", "  کارکرد به‌روزرسانی شد.\n"},
    {"  Service recorded.\n", "  سرویس ثبت شد.\n"},
    {"  Backup written to ", "  پشتیبان نوشته شد در "},
    {"CAR", "خودرو"},
    {"  Gross income", "  درآمد ناخالص"},
    {"  Maintenance costs", "  هزینه‌های تعمیرات"},
    {"  NET revenue", "  درآمد خالص"},
    {"  --serve and --demo cannot be combined.\n", "  --serve و --demo با هم جمع "
                                                   "نمی‌شوند.\n"},
    // ---- v3.15.0: per-label menus, new screens and facade messages ----
    // clang-format off: long Persian literals make clang-format oscillate
    // between line breaks (it never converges), so this block is laid
    // out by hand - one entry per line.
    {"Account", "حساب کاربری"},
    {"Bill & loyalty", "قبض و وفاداری"},
    {"Bookings", "رزروها"},
    {"Data", "داده‌ها"},
    {"Find a car", "یافتن خودرو"},
    {"Fleet", "ناوگان"},
    {"Front desk", "پیشخوان"},
    {"People", "کاربران"},
    {"Reports", "گزارش‌ها"},
    {"Waitlist", "صف انتظار"},
    {"Cancel a booking", "لغو یک رزرو"},
    {"Change a car's daily rate", "تغییر نرخ روزانهٔ خودرو"},
    {"Change my password", "تغییر رمز عبور من"},
    {"Driving licenses (review & record)", "گواهینامه‌ها (بازبینی و ثبت)"},
    {"Fleet service (odometer & status)", "سرویس ناوگان (کارکرد و وضعیت)"},
    {"Back up data files now", "پشتیبان‌گیری فوری از داده‌ها"},
    {"Reset a user's password", "بازنشانی رمز عبور کاربر"},
    {"Retire a car from the fleet", "خارج‌کردن خودرو از ناوگان"},
    {"User directory", "فهرست کاربران"},
    {"\n  INVOICE | ", "\n  صورت‌حساب | "},
    {"\n  Input closed - saving and exiting.\n", "\n  ورودی بسته شد — ذخیره و خروج.\n"},
    {"\n  Offline password reset for ", "\n  بازنشانی آفلاین رمز عبور برای "},
    {"\n  USER DIRECTORY (", "\n  فهرست کاربران ("},
    {"\n--- CHANGE MY PASSWORD ---\n", "\n--- تغییر رمز عبور من ---\n"},
    {"    ... and ", "    ... و "},
    {" more.\n", " مورد دیگر.\n"},
    {"  (added to the customer's bill)\n", "  (به قبض مشتری افزوده شد)\n"},
    {"  Booking #id to cancel (empty = keep all): ", "  شمارهٔ رزرو برای لغو (خالی = نگه‌داشتن همه): "},
    {"  Car to retire: ", "  خودرو برای خارج‌کردن: "},
    {"  Could not save data: ", "  ذخیرهٔ داده‌ها ممکن نشد: "},
    {"  Current daily rate: ", "  نرخ روزانهٔ فعلی: "},
    {"  Current password: ", "  رمز عبور فعلی: "},
    {"  Daily rate updated - returns are invoiced at the new rate.\n", "  نرخ روزانه به‌روز شد — بازگشت‌ها با نرخ جدید صورت‌حساب می‌شوند.\n"},
    {"  Data saved again - the earlier problem is resolved.\n", "  داده‌ها دوباره ذخیره شد — مشکل قبلی برطرف شد.\n"},
    {"  Discount  ", "  تخفیف     "},
    {"  Exit anyway and LOSE the unsaved changes? (y/N): ", "  با این حال خارج می‌شوید و تغییرات ذخیره‌نشده از دست برود؟ (y/N): "},
    {"  Late fee  ", "  جریمهٔ تأخیر  "},
    {"  Logged out - the data is NOT saved yet; it is retried\n  on the next action and at exit.\n", "  از حساب خارج شدید — داده‌ها هنوز ذخیره نشده‌اند؛ ذخیره در\n  اقدام بعدی و هنگام خروج دوباره تلاش می‌شود.\n"},
    {"  Login failed: wrong username or password, or the account is\n  locked (3 failed attempts lock it - ask a manager).\n", "  ورود ناموفق: نام کاربری یا رمز عبور نادرست است، یا حساب\n  قفل شده (۳ تلاش ناموفق حساب را قفل می‌کند — به مدیر بگویید).\n"},
    {"  Loyalty   +", "  وفاداری   +"},
    {"  Move one with option 13, cancel one with option 14.\n", "  برای جابه‌جایی گزینهٔ ۱۳ و برای لغو گزینهٔ ۱۴ را بزنید.\n"},
    {"  New daily rate: ", "  نرخ روزانهٔ جدید: "},
    {"  New password (min 8 chars): ", "  رمز عبور جدید (حداقل ۸ نویسه): "},
    {"  Not confirmed - the car stays in the fleet.\n", "  تأیید نشد — خودرو در ناوگان می‌ماند.\n"},
    {"  Password (min 8 chars): ", "  رمز عبور (حداقل ۸ نویسه): "},
    {"  Password changed.\n", "  رمز عبور تغییر کرد.\n"},
    {"  Password of \"", "  رمز عبور «"},
    {"  Password set and account unlocked - you can log in now.\n", "  رمز عبور تنظیم و حساب باز شد — اکنون می‌توانید وارد شوید.\n"},
    {"  Rental    ", "  اجاره     "},
    {"  Repeat the new password: ", "  تکرار رمز عبور جدید: "},
    {"  Restored the previous session from browser storage.\n", "  نشست قبلی از حافظهٔ مرورگر بازیابی شد.\n"},
    {"  Staying in the program - free up disk space or fix the folder\n  permissions, then save again (manager option 14).\n", "  در برنامه می‌مانید — فضای دیسک را آزاد یا مجوزهای پوشه را\n  اصلاح کنید و دوباره ذخیره کنید (گزینهٔ ۱۴ مدیر).\n"},
    {"  TOTAL     ", "  جمع کل    "},
    {"  The original files were preserved in ", "  فایل‌های اصلی نگه‌داری شدند در "},
    {"  The pickup date has already passed - choose today or later.\n", "  تاریخ تحویل گذشته است — امروز یا بعد از آن را انتخاب کنید.\n"},
    {"  The two new passwords differ - nothing changed.\n", "  دو رمز عبور جدید یکسان نیستند — چیزی تغییر نکرد.\n"},
    {"  Type the car name again to confirm: ", "  برای تأیید، نام خودرو را دوباره بنویسید: "},
    {"  Usernames: letters, digits, '.', '_' or '-' (up to 32).\n", "  نام کاربری: حرف، رقم، '.'، '_' یا '-' (حداکثر ۳۲).\n"},
    {"  Warning: some saved data was damaged - ", "  هشدار: بخشی از داده‌های ذخیره‌شده آسیب دیده بود — "},
    {" accounts)\n", " حساب)\n"},
    {" cancelled.\n", " لغو شد.\n"},
    {" day(s) late, returned ", " روز تأخیر، بازگشت در "},
    {" points, rank now ", " امتیاز، رتبهٔ فعلی "},
    {" row(s) skipped, ", " ردیف کنار گذاشته شد، "},
    {" value(s) reset to safe defaults:\n", " مقدار به پیش‌فرض امن برگشت:\n"},
    {" waitlist wish(es) for it were withdrawn.\n", " درخواست صف انتظار برای آن لغو شد.\n"},
    {"\" reset; the account is unlocked.\n", "» بازنشانی شد؛ حساب باز شد.\n"},
    {"\" retired from the fleet.\n", "» از ناوگان خارج شد.\n"},
    {"  \"", "  «"},
    {"% long rental", "٪ اجارهٔ طولانی"},
    {"BALANCE", "بدهی"},
    {"LICENSE", "گواهینامه"},
    {"LOCKED", "قفل"},
    {"ROLE", "نقش"},
    {"TIER", "رتبه"},
    {"USERNAME", "نام کاربری"},
    {"active", "فعال"},
    {"Username cannot be empty.", "نام کاربری نمی‌تواند خالی باشد."},
    {"Username is too long (at most 32 characters).", "نام کاربری بیش از حد طولانی است (حداکثر ۳۲ نویسه)."},
    {"Username is not valid UTF-8 text.", "نام کاربری متن UTF-8 معتبری نیست."},
    {"Username must start with a letter or a digit.", "نام کاربری باید با حرف یا رقم شروع شود."},
    {"Username may only use letters, digits, '.', '_' and '-'.", "نام کاربری فقط می‌تواند حرف، رقم، '.'، '_' و '-' داشته باشد."},
    {"Password must be at least 8 characters.", "رمز عبور باید دست‌کم ۸ نویسه باشد."},
    {"Password is too long (at most 128 characters).", "رمز عبور بیش از حد طولانی است (حداکثر ۱۲۸ نویسه)."},
    {"Password cannot contain line breaks or NUL bytes.", "رمز عبور نمی‌تواند شکست خط یا بایت NUL داشته باشد."},
    {"Username already taken.", "این نام کاربری قبلاً گرفته شده است."},
    {"Role must be Staff or Manager.", "نقش باید Staff یا Manager باشد."},
    {"Only managers can create staff accounts.", "فقط مدیران می‌توانند حساب کارمند بسازند."},
    {"A car with this name already exists.", "خودرویی با این نام از قبل وجود دارد."},
    {"Car name cannot be empty.", "نام خودرو نمی‌تواند خالی باشد."},
    {"Car name is too long (at most 40 characters).", "نام خودرو بیش از حد طولانی است (حداکثر ۴۰ نویسه)."},
    {"Car name contains invalid characters.", "نام خودرو نویسه‌های نامعتبر دارد."},
    {"Car name cannot start or end with a space.", "نام خودرو نمی‌تواند با فاصله شروع یا تمام شود."},
    {"Brand cannot be empty.", "برند نمی‌تواند خالی باشد."},
    {"Brand is too long (at most 40 characters).", "برند بیش از حد طولانی است (حداکثر ۴۰ نویسه)."},
    {"Brand contains invalid characters.", "برند نویسه‌های نامعتبر دارد."},
    {"Brand cannot start or end with a space.", "برند نمی‌تواند با فاصله شروع یا تمام شود."},
    {"Daily rate must be a number above 0 and at most 100000.", "نرخ روزانه باید عددی بزرگ‌تر از ۰ و حداکثر ۱۰۰۰۰۰ باشد."},
    {"Only managers can add cars.", "فقط مدیران می‌توانند خودرو اضافه کنند."},
    {"You cannot block your own account.", "نمی‌توانید حساب خودتان را مسدود کنید."},
    {"Refused: that is the last active manager account.", "رد شد: این آخرین حساب مدیر فعال است."},
    {"No such user.", "چنین کاربری وجود ندارد."},
    {"Only managers can block accounts.", "فقط مدیران می‌توانند حساب‌ها را مسدود کنند."},
    {"Log in first.", "ابتدا وارد شوید."},
    {"The current password is wrong.", "رمز عبور فعلی نادرست است."},
    {"Wrong current password - the account is now locked; a manager can unlock it.", "رمز عبور فعلی نادرست است — حساب اکنون قفل شد؛ مدیر می‌تواند آن را باز کند."},
    {"The new password must differ from the current one.", "رمز عبور جدید باید با رمز فعلی متفاوت باشد."},
    {"Only managers can reset passwords.", "فقط مدیران می‌توانند رمز عبور را بازنشانی کنند."},
    {"Use 'Change my password' for your own account.", "برای حساب خودتان از «تغییر رمز عبور من» استفاده کنید."},
    {"Only managers can change daily rates.", "فقط مدیران می‌توانند نرخ روزانه را تغییر دهند."},
    {"Car not found.", "خودرو یافت نشد."},
    {"View fleet", "مشاهدهٔ ناوگان"},
    {"Search car by name", "جست‌وجوی خودرو با نام"},
    {"My reservations", "رزروهای من"},
    {"Make a reservation", "ثبت رزرو"},
    {"Find cars free for a date range", "خودروهای آزاد در یک بازه"},
    {"Join a waitlist", "عضویت در صف انتظار"},
    {"My waitlist (leave)", "صف انتظار من (خروج)"},
    {"Renew a rental", "تمدید اجاره"},
    {"Pay my bill", "پرداخت قبض"},
    {"My loyalty card", "کارت وفاداری"},
    {"Redeem points on my bill", "بازخرید امتیاز از قبض"},
    {"Logout", "خروج از حساب"},
    {"Change a booking (move dates)", "تغییر یک رزرو (جابه‌جایی تاریخ)"},
    {"Deliver car to customer", "تحویل خودرو به مشتری"},
    {"Process car return (with penalty)", "ثبت بازگشت خودرو (با جریمه)"},
    {"Send car to maintenance", "ارسال به تعمیرات"},
    {"Finish maintenance", "پایان تعمیرات"},
    {"Show maintenance history", "نمایش سابقهٔ تعمیرات"},
    {"Serve waitlist now", "سرویس صف انتظار"},
    {"Add car", "افزودن خودرو"},
    {"View fleet (insertion order)", "مشاهدهٔ ناوگان (ترتیب افزودن)"},
    {"View fleet (sorted by name - AVL index)", "مشاهدهٔ ناوگان (مرتب بر اساس نام - شاخص AVL)"},
    {"Search fleet by keyword", "جست‌وجوی ناوگان با کلیدواژه"},
    {"Fleet statistics", "آمار ناوگان"},
    {"Fleet analytics dashboard", "داشبورد تحلیلی ناوگان"},
    {"Audit log (who did what)", "لاگ حسابرسی (چه‌کسی چه‌کاری)"},
    {"Loyalty program overview", "نمای برنامهٔ وفاداری"},
    {"Income report", "گزارش درآمد"},
    {"Export CSV & JSON reports", "خروجی CSV و JSON"},
    {"Block user", "مسدودکردن کاربر"},
    {"Unblock user", "رفع مسدودی کاربر"},
    {"Create staff account", "ساخت حساب کارمند"},
    {"Save data to disk", "ذخیرهٔ داده‌ها روی دیسک"},
    {"Save & logout", "ذخیره و خروج از حساب"},
    {"Exit program", "خروج از برنامه"},
    {"Monthly report (revenue & bookings)", "گزارش ماهانه (درآمد و رزروها)"},
    {"Save monthly report as PNG", "ذخیرهٔ گزارش ماهانه به‌صورت PNG"},
    {"Save loyalty overview as PNG", "ذخیرهٔ نمای وفاداری به‌صورت PNG"},
    {"Save analytics dashboard as PNG", "ذخیرهٔ داشبورد تحلیلی به‌صورت PNG"},
    {"Save all three reports as one PDF", "ذخیرهٔ هر سهٔ گزارش در یک PDF"},
    // clang-format on
};

const std::unordered_map<std::string, const char *> &map()
{
    static const std::unordered_map<std::string, const char *> m = []
    {
        std::unordered_map<std::string, const char *> mm;
        for (const Pair &p : kTable)
            mm.emplace(p.en, p.fa);
        return mm;
    }();
    return m;
}

Lang g_lang = Lang::En;
const char *kDataFile = "data/lang.txt";

} // namespace

void setLang(Lang lang)
{
    g_lang = lang;
}

bool setLangByName(const std::string &name)
{
    std::string lower;
    for (char c : name)
        lower += static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    if (lower == "fa")
    {
        setLang(Lang::Fa);
        return true;
    }
    if (lower == "en")
    {
        setLang(Lang::En);
        return true;
    }
    return false;
}

Lang lang()
{
    return g_lang;
}

const char *tr(const char *key)
{
    if (key == nullptr || *key == '\0' || g_lang == Lang::En)
        return key;
    const auto &m = map();
    const auto it = m.find(key);
    return it == m.end() ? key : it->second;
}

std::string trStr(const std::string &key)
{
    return tr(key.c_str());
}

void loadPersisted()
{
    std::ifstream in(kDataFile);
    std::string value;
    if (in >> value)
        setLangByName(value); // unknown tokens silently keep English
}

bool persist()
{
    std::error_code ec;
    std::filesystem::create_directories("data", ec);
    std::ofstream out(kDataFile);
    if (!out)
        return false;
    out << langCode() << "\n";
    return static_cast<bool>(out);
}

const char *langCode()
{
    return g_lang == Lang::Fa ? "fa" : "en";
}

} // namespace i18n
