# API checks

Three tools that ask the same question from three sides: what of Android's API does Win.apk not
have? Each says in its header how it is run.

| File | What it reads | What it lists |
|---|---|---|
| `ApiSurface.java`, `run.sh`, `missing.txt` | The SDK's `android.jar` (API 34) and a staged runtime | Every public or protected class, method and field of the API that would not link. **A gate**: the list may only shrink |
| `ApiCheck.java` | Converted apps (`classes.jar`) and a staged runtime's `lib` | The platform members those apps name that do not resolve, by the number of apps. Run by hand |
| `Completeness.java` | `android-framework.jar` and Robolectric's android-all | Framework methods that are missing or present but empty next to Android's. Run by hand |

## The API-surface gate

An app is compiled against the SDK's `android.jar`. Every public and protected member there is a
name its code may use, and on a device each one resolves. In Win.apk the class of that name is
whichever jar of the class path has it first (`lib/aosp-app.jar`, `aosp-views.jar`,
`aosp-resources.jar`, `aosp-graphics.jar`, `android-framework.jar`, `macapk-loader.jar`, bcprov: the
order of `host/runtime_main.cpp`'s `jvm_options`), after the JDK and the classes patched into it
(`lib/java_base_patch`, `lib/jdk_unsupported_patch`). A class of a package some JDK module has
(`java.*`, and `javax.crypto`, `org.w3c.dom` and the like) is the JDK's or nobody's: the class loader
never looks for it in a jar. A member that class lacks is a
`NoSuchMethodError`, a `NoSuchFieldError` or a `NoClassDefFoundError` in the app, and only when its
code gets there: a user finds it, not a build.

`ApiSurface.java` resolves the whole surface the way the JVM does, by name and descriptor, up the
superclasses and then the interfaces, and writes what does not resolve, one sorted line each:

```
C owner                      a class nothing has
C owner !access              a class that is there but not public
C owner !loads absent        a class whose superclass or interface nothing has: it cannot load
S owner !extends super       a class that is not a subclass or implementor of the API's super
M owner.name(desc)           a method nothing on the way up declares
M owner.name(desc) !access   a method found, but less accessible than the API's
M owner.name(desc) !static   a method found, static where the API's is not or the other way
F owner.name:desc            a field, with the same two notes
```

The members of a class that is absent or cannot load are not listed; its `C` line stands for them, so
a class that arrives may bring `M` and `F` lines of its own (below). Synthetic members are skipped.

What it does not see: what a member does (`Completeness.java` looks at bodies), hidden API that apps
reach by reflection, and a class that links but fails in its static initializer.

### Running it

```sh
windows/test/apicheck/run.sh "$ANDROID_HOME/platforms/android-34/android.jar" <stage> [out]
```

`<stage>` is a staged runtime (`stage_runtime.sh`; CI's `runtime-stage` artifact). Linux or MSYS2,
JDK 21 or later, no other dependency, about a second. The JDK's classes are read from `<stage>/jre`
when the stage has the shipped one (`bake_jre.sh`), else from the JDK running the tool: the list in
`missing.txt` belongs to one of the two, so CI must always run it the same way. It writes
`<out>/missing.txt` (this run's list), `<out>/apicheck.txt` (the log) and `<out>/summary.md`
(default `<stage>/.build/apicheck`), and compares with `missing.txt` beside the script:

- a line missing now that the list does not have is printed as `NEW ...` and the run **fails**
  (exit status 1);
- a line of the list that resolves now is printed as `newly present ...`; the run passes. Take those
  lines out of `missing.txt` in the same change, so that the member cannot be lost again unnoticed;
- exit status 2: nothing was compared (a jar of the stage or the `android.jar` could not be read).

### The list

`missing.txt` is this gate's only state: blank lines and lines that start with `#` are comments, every
other line is one line of the tool's output. It is **not in the tree until CI has seeded it**, since
it can only come from a real stage:

1. With no `missing.txt`, `run.sh` writes it from the run (two comment lines, then the list) beside
   itself and passes. In CI that copy is lost with the checkout, so the job uploads `<out>/` as an
   artifact.
2. Download `missing.txt` from that run's artifact and check it in as
   `windows/test/apicheck/missing.txt` (the comment lines are optional). From then on the gate is
   on.

Updating it later is the same: a run's `<out>/missing.txt` is always the whole current list. Lines may
be taken out (a member was added: the point of the list is to be worked down, most used first; see
`ApiCheck.java` for which members apps name). A line may be added only with its reason in the pull
request, in two cases: a class that arrived with members missing (its `C` line goes, `M` and `F`
lines of its own come: compare the class, not the count), and a member Win.apk deliberately answers
differently from Android, which the project's rules ask to be said in the docs too.

### Its own test

`selftest.sh [work dir]` builds a small API jar and a small stage with `javac` (one case of every
line above and of every way a member is found: the class itself, a superclass in a later jar, an
interface, the JDK, a patched JDK class, a class an earlier jar shadows) and drives `run.sh`
through the list's rules: the first run seeds, the same stage passes, a lost member fails and is
named, a gained one is reported. It needs only a JDK and prints `ALL PASSED`.
