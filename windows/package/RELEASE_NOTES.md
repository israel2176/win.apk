**Win.apk 1.2.** Win.apk runs Android apps directly on your Windows 10/11 (x64) PC, as ordinary Windows programs: each app gets its own window, Start menu entry and notifications, with no emulator and no virtual machine. It is an unofficial port of [Mac.apk](https://github.com/kksimp/Mac.apk).

> Not code-signed yet: SmartScreen may warn. Click **More info**, then **Run anyway**.

## What's new in 1.2

### App fixes
Fixed problems that kept apps from starting or working, among them Chrome, soundcore and Yango, apps on Unity 6 and .NET, voice and video calls in apps on WebRTC, and AOSP's Files and Gallery. Several hundred system functions that apps' native code calls were added or corrected, checked with Google's own Android tests.

### New
- **Clear storage and Clear cache** in App details, with the size of each.
- **Report a problem without a GitHub account.**
- **A fingerprint is checked directly** when an app asks for one alone; the Windows Hello PIN no longer passes for it.
- **Video on the graphics card**, where its driver can decode it.
- **A folder you pick for an app** can be used by it, a music player's for example.
- **An app's shortcuts**, a new message for example, are in the menu of its taskbar button.
- **Apps read aloud** with Windows' voices, Hebrew included when Windows has a Hebrew voice.
- **An app's own links** (its URL scheme) open it from Windows.
- **The PC stays awake** while an app asks for it, during a video for example.
- **Dates and numbers** in apps follow your Windows display language, as on a phone, not the regional format.
- **The mouse pointer** takes the shape the app gives it.
- **Bluetooth headsets** connected to Windows are seen by apps.
- **An on-screen keyboard** for an app that needs one, turned on in its App details.
- **Dark mode**: apps follow Windows' dark or light mode for apps, also while they run.
- **Sound in more videos**: Vorbis sound plays in apps that decode video themselves.
- **Tilt and light sensors**: apps get the PC's accelerometer, gyroscope and light sensor, on a PC that has them.
- **Smoother movement**: apps draw at your monitor's refresh rate, and screens and dialogs open and close with Android's animations.

### Stability
- A click on an app's starting window no longer brings up "isn't responding".
- Apps start faster.
- An app opened maximized starts at its full size.
- **Remove**, with "Also remove accounts and data", deletes all of the app's data.
- **Remove** with data deletes only that app's folders, never another app's whose name starts the same.
- **Clear storage** keeps special access you gave the app, such as All files access, and neither it nor Clear cache follows a link out of the app's folders.
- An app's `.apk` files opened together install only when one developer signed them all.
- After updating from 1.1, an app's device-protected storage starts empty once; most apps keep nothing there.
- Finished downloads and interrupted installs no longer take up disk space.

<div dir="rtl">

## מה חדש ב-1.2

### תיקונים באפליקציות
תוקנו בעיות שמנעו מאפליקציות לעלות או לעבוד, בין השאר ב-Chrome, ב-soundcore וב-Yango, באפליקציות שבנויות על Unity 6 ועל ‎.NET, בשיחות קול ווידאו באפליקציות שמשתמשות ב-WebRTC, ובאפליקציות הקבצים והגלריה של אנדרואיד. נוספו ותוקנו כמה מאות פונקציות מערכת שאפליקציות משתמשות בהן, והן נבדקו עם המבחנים של Google עצמה לאנדרואיד.

### חדש
- **ניקוי אחסון וניקוי מטמון** בפרטי האפליקציה, עם הגודל של כל אחד.
- **דיווח על בעיה בלי חשבון GitHub.**
- **טביעת אצבע נבדקת ישירות** כשאפליקציה מבקשת רק אותה, וקוד ה-PIN של Windows Hello כבר לא מחליף אותה.
- **וידאו דרך כרטיס המסך**, כשהוא תומך בזה.
- **תיקייה שבוחרים לאפליקציה** זמינה לה, למשל בנגן מוזיקה.
- **קיצורי הדרך של אפליקציה**, למשל הודעה חדשה, מופיעים בלחיצה ימנית על הסמל שלה בשורת המשימות.
- **הקראת טקסט**: אפליקציות מקריאות בקולות של Windows, גם בעברית כשמותקן ב-Windows קול עברי.
- **קישורים מיוחדים של אפליקציה** פותחים אותה מתוך Windows.
- **המחשב לא נרדם** כשאפליקציה מבקשת זאת, למשל בזמן סרטון.
- **תאריכים ומספרים** באפליקציות מוצגים לפי שפת התצוגה של Windows, כמו בטלפון, ולא לפי התבנית האזורית.
- **סמן העכבר** מקבל את הצורה שהאפליקציה קובעת.
- **אוזניות Bluetooth** שמחוברות ל-Windows מזוהות באפליקציות.
- **מקלדת על המסך** לאפליקציה שצריכה אותה. מפעילים אותה בפרטי האפליקציה.
- **מצב כהה**: אפליקציות עוקבות אחרי המצב הכהה או הבהיר של Windows לאפליקציות, גם בזמן שהן פועלות.
- **קול בעוד סרטונים**: קול בפורמט Vorbis מתנגן באפליקציות שמפענחות וידאו בעצמן.
- **חיישני הטיה ואור**: אפליקציות מקבלות את מד התאוצה, הג'ירוסקופ וחיישן האור של המחשב, במחשב שיש לו כאלה.
- **תנועה חלקה יותר**: אפליקציות מציירות בקצב הרענון של המסך, ומסכים וחלונות דו-שיח נפתחים ונסגרים עם האנימציות של אנדרואיד.

### יציבות
- **לחיצה על חלון הפתיחה** של אפליקציה כבר לא מקפיצה "האפליקציה לא מגיבה".
- **אפליקציות נפתחות מהר יותר**.
- **אפליקציה שנפתחת מוגדלת** עולה מיד בגודל המלא.
- **הסרת אפליקציה** עם "להסיר גם חשבונות ונתונים" מוחקת את כל הנתונים שלה.
- **הסרת אפליקציה** עם הנתונים מוחקת רק את התיקיות שלה, ולא של אפליקציה אחרת ששמה מתחיל אותו דבר.
- **ניקוי אחסון** משאיר גישה מיוחדת שנתתם לאפליקציה, למשל גישה לכל הקבצים, והוא וניקוי המטמון לא יוצאים דרך קישור אל מחוץ לתיקיות של האפליקציה.
- **קובצי `.apk` של אפליקציה** שנפתחים יחד מותקנים רק כשמפתח אחד חתם על כולם.
- **אחרי עדכון מגרסה 1.1** האחסון המוגן-מכשיר של אפליקציה מתחיל ריק פעם אחת; רוב האפליקציות לא שומרות בו דבר.
- **הורדות שהסתיימו והתקנות שנקטעו** כבר לא תופסות מקום בדיסק.

</div>

## Download
- **`Win.apk-Setup.exe`**: the installer (per user, no administrator rights). Recommended.
- **`Win.apk-windows-x64.zip`**: portable; unzip it and run `Win.apk.exe`.

## What it does
- **Apps as on a phone.** Apps run on Android 14's own app, view and graphics code, drawn on your graphics card.
- **A built-in Store.** Search Google Play's catalogue and install free apps from inside Win.apk.
- **Install any app file.** `.apk`, `.apkm`, `.xapk` and `.apks`, by double-click or drag and drop. A copy from another developer warns before it replaces an installed app.
- **ARM apps too.** Apps that ship only 64-bit ARM code are translated for your PC.
- **Your PC's hardware.** Webcam, microphone, location, Bluetooth, game controllers and your Windows folders. A picture file can stand in for the camera: a phone's photo of a cheque, for a bank's scanner.
- **Google services (experimental).** Google Play services and the Play Store, with a guided setup.
- **App links open in the app.** A sign-in link in an e-mail opens the app it belongs to, as on a phone, with Win.apk's Chrome extension, or from Settings > Links > Open a link.
- English and Hebrew, light and dark.

## Limitations
- Apps with only 32-bit ARM (`armeabi-v7a`) code do not run.
- No in-app purchases or Play Integrity; no compass or step sensor.
- No phone calls: caller-ID and dialer apps open, but no call reaches them.

[Getting started](https://github.com/israel2176/win.apk/blob/main/docs/getting-started.md) · [What works](https://github.com/israel2176/win.apk/blob/main/docs/APPS.md) · [User guide](https://github.com/israel2176/win.apk/blob/main/docs/USER_GUIDE.md) · [עברית](https://github.com/israel2176/win.apk/blob/main/README.he.md). Found a problem? Use **Report a problem** in Win.apk, or [open an issue](https://github.com/israel2176/win.apk/issues/new/choose).
