# Mocor JAR Runner & Skills

מאגר ייעודי המכיל אך ורק את קבצי המקור והסקילים של **קורא ה־JAR (J2ME / MIDP 2.0 JVM)** עבור Unisoc UMS9117 / Mocor RTOS (240×320).

## מבנה המאגר

- `jar_runner/` — קוד המקור המלא של קורא ה־JAR (מפרש JVM, טוען מחלקות ו־ZIP, גרפיקה/PNG/LCDUI, שמירת RMS, מתמטיקה ותאריכים, ממשק משתמש, `natives.def`, סקריפטי בנייה ו־`host/` לבדיקה על מחשב).
- `theme/` — שני קבצי ה־header המינימליים (`ui_tone.h`, `ui_shape.h`) הדרושים להידור `jar_runner` בצורה עצמאית.
- `skills/jar-unpack-edit/SKILL.md` — סקיל מפורט לפירוק, הנדסה לאחור, עריכה (משאבים, מניפסט, Bytecode, הידור מחדש ו־Preverification), אריזה מחדש ואימות של קבצי `.jar`/`.jad`.
- `skills/j2me-to-mocor-port/SKILL.md` — סקיל להנדסה לאחור ופורטינג של יישומי/משחקי J2ME `.jar` ל־Mocor RTOS.
