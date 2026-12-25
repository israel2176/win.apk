#!/usr/bin/env bash
# build.sh -- Robolectric's own tests of the framework, as two apps built with the SDK's tools alone:
#
#   windows/test/ctesque/build.sh <out dir> [ctesque|nativegraphics]    # needs ANDROID_HOME, a JDK 17+
#
#   ctesque.apk         integration_tests/ctesque: tests that pass on a device as well (its name: CTS-like)
#   nativegraphics.apk  integration_tests/nativegraphics: CTS's graphics tests, as Robolectric keeps them
#
# The sources are AOSP's copy of Robolectric (external/robolectric, android16-release), as they are but for
# three things: the classes a module's leave_out.txt names, one test that needs Mockito, and the name of
# org.robolectric.RuntimeEnvironment, of which Win.apk's graphics have their own (dev.winapk.ctesque's here).
# standin/ has the rest the tests name of Robolectric itself, answered as on a device; src/ the activity
# that runs them. The libraries are jars.txt's, each checked against its SHA-256.
set -euo pipefail
HERE="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" >/dev/null 2>&1 && pwd)"
OUT="${1:?usage: build.sh <out dir> [ctesque|nativegraphics]}"
MODULES="${2:-ctesque nativegraphics}"
SDK="${ANDROID_HOME:-${ANDROID_SDK_ROOT:?no Android SDK (ANDROID_HOME)}}"
BT="$(ls -d "$SDK"/build-tools/*/ | sort -V | tail -1)"
ANDROID_JAR="$SDK/platforms/android-34/android.jar"
JBIN="${JAVA_HOME:+$JAVA_HOME/bin/}"
SOURCES=https://android.googlesource.com/platform/external/robolectric/+archive/refs/heads/android16-release
MAVEN=(https://maven-central.storage-download.googleapis.com/maven2 https://dl.google.com/dl/android/maven2)
mkdir -p "$OUT/work/it" "$OUT/work/lib" "$OUT/work/get"
OUT="$(cd -- "$OUT" && pwd)"
W="$OUT/work"
cd "$W"

for m in ctesque nativegraphics testapp; do
    [[ -d it/$m/src ]] && continue
    dir=integration_tests/$m
    [[ $m != testapp ]] || dir=testapp
    mkdir -p "it/$m"
    curl -fsSL --retry 4 "$SOURCES/$dir.tar.gz" | tar xz -C "it/$m"
done
# testReplacementFontMetricsTest, and the imports only it needs.
python3 - it/nativegraphics/src/test/java/org/robolectric/shadows/ShadowNativeStaticLayoutTest.java <<'PY'
import re, sys
text = open(sys.argv[1], encoding="utf-8").read()
start = re.search(r"\n(?:  @[^\n]*\n)+  public void testReplacementFontMetricsTest\(", text)
if start:
    end = text.index("\n  }\n", start.start()) + 5
    text = text[:start.start()] + text[end:]
    text = re.sub(r"import (?:static )?org\.mockito[^\n]*\n", "", text)
    open(sys.argv[1], "w", encoding="utf-8", newline="\n").write(text)
PY

while read -r coordinates sha; do
    [[ $coordinates != \#* ]] || continue
    IFS=: read -r group name version type <<< "$coordinates"
    file="get/$name-$version.$type"
    if ! echo "$sha  $file" | sha256sum -c --status 2> /dev/null; then
        for from in "${MAVEN[@]}"; do
            ! curl -fsSL --retry 2 -o "$file" "$from/${group//.//}/$name/$version/$name-$version.$type" 2> /dev/null || break
        done
        echo "$sha  $file" | sha256sum -c --quiet
    fi
    [[ $name != r8 ]] || continue
    if [[ $type == aar ]]; then
        unzip -qop "$file" classes.jar > "lib/$name-$version.aar.jar"
    else
        cp "$file" lib/
    fi
done < "$HERE/jars.txt"
# D8 stops at this annotation's inner class, which no test uses.
zip -qd lib/annotations-4.16.jar 'org/robolectric/annotation/experimental/*'
rm -rf core
unzip -qo get/core-1.6.1.aar 'res/*' -d core
"$BT/aapt2" compile --dir core/res -o core.zip
# What android.jar leaves out of the API (@hide), as the tests' own build has it.
"$HERE/../aospgfx/fetch.sh" "$W/deps" jar > /dev/null
LIBS=(lib/*.jar)
CP="$(IFS=:; echo "${LIBS[*]}"):deps/android-all-14.jar:$ANDROID_JAR"

for m in $MODULES; do
    D="$W/$m"
    rm -rf "$D"
    mkdir -p "$D"/{classes,gen,dex,assets,renamed}
    if [[ $m == ctesque ]]; then
        app=it/testapp/src/main tests=it/ctesque/src/sharedTest sources=(it/testapp/src/main/java it/ctesque/src/sharedTest)
    else
        app=it/nativegraphics/src/main tests=it/nativegraphics/src/test sources=(it/nativegraphics/src/test)
    fi
    leave="$D/leave_out.txt"
    grep -v '^#' "$HERE/$m/leave_out.txt" > "$leave" || true
    out() { if [[ -s $leave ]]; then grep -vf "$leave"; else cat; fi; }
    cp -r "$app/assets/." "$D/assets/"
    find "$tests" -name '*Test.java' | out | sed -E 's,.*/java/,,; s,\.java$,,; s,/,.,g' | LC_ALL=C sort > "$D/assets/tests.txt"
    "$BT/aapt2" compile --dir "$app/res" -o "$D/res.zip"
    "$BT/aapt2" link -o "$D/unsigned.apk" -I "$ANDROID_JAR" --manifest "$HERE/$m/AndroidManifest.xml" --java "$D/gen" \
        --extra-packages org.robolectric:org.robolectric.integrationtests.ctesque --auto-add-overlay -A "$D/assets" \
        core.zip "$D/res.zip"
    find "$HERE/src" "$HERE/standin" "${sources[@]}" "$D/gen" -name '*.java' | out > "$D/all.txt"
    grep -l 'org\.robolectric\.RuntimeEnvironment' $(cat "$D/all.txt") > "$D/rename.txt"
    while read -r f; do
        to="$D/renamed/${f#*/java/}"
        mkdir -p "$(dirname "$to")"
        sed 's/org\.robolectric\.RuntimeEnvironment/dev.winapk.ctesque.RuntimeEnvironment/' "$f" > "$to"
    done < "$D/rename.txt"
    { grep -vxFf "$D/rename.txt" "$D/all.txt"; find "$D/renamed" -name '*.java'; } > "$D/sources.txt"
    # -parameters: D8 stops at JDK 21's record of an anonymous class's parameters, which has no names.
    "${JBIN}javac" -parameters -source 17 -target 17 -nowarn -Xlint:-options -encoding UTF-8 -cp "$CP" -d "$D/classes" \
        @"$D/sources.txt" > "$D/javac.log" 2>&1 || { grep -A3 'error:' "$D/javac.log"; exit 1; }
    find "$D/classes" -name '*.class' > "$D/classes.txt"
    "${JBIN}java" -cp get/r8-8.9.35.jar com.android.tools.r8.D8 --min-api 28 --lib "$ANDROID_JAR" --output "$D/dex" \
        "${LIBS[@]}" @"$D/classes.txt" > "$D/d8.log" 2>&1 || { grep -iE 'error' "$D/d8.log"; exit 1; }
    (cd "$D/dex" && "${JBIN}jar" uf ../unsigned.apk ./*.dex)
    [[ ! -d $tests/resources ]] || "${JBIN}jar" uf "$D/unsigned.apk" -C "$tests/resources" .
    [[ -s key.jks ]] || "${JBIN}keytool" -genkeypair -keystore key.jks -storepass ctesque -keypass ctesque -alias ctesque \
        -keyalg RSA -keysize 2048 -validity 3650 -dname "CN=Win.apk Robolectric tests" > /dev/null 2>&1
    "${JBIN}java" -jar "$BT/lib/apksigner.jar" sign --ks key.jks --ks-pass pass:ctesque --out "$OUT/$m.apk" "$D/unsigned.apk"
    echo "[ctesque] $OUT/$m.apk"
done
