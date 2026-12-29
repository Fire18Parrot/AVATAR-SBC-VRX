#!/bin/bash
# build.sh : makes vrxview.apk without Gradle. ANDROID_SDK=folder with build-tools 35.0.1, platform 35 and jdk17; signed with your own debug key
# no Gradle: one source file and no libraries, so the SDK's own tools are enough
set -e; cd "$(dirname "$0")"; S=${ANDROID_SDK:?set ANDROID_SDK to the folder of the Android SDK}; B=$S/build-tools/35.0.1; A=$S/platforms/android-35/android.jar; export JAVA_HOME=$(ls -d $S/jdk17/*/ $S/jdk17 | while read d; do [ -x "$d/bin/javac" ] && echo "$d" && break; done); export PATH=$JAVA_HOME/bin:$PATH
T=$(mktemp -d); trap 'rm -rf "${T:?}"' EXIT; $B/aapt2 compile --dir res -o $T/r.zip; $B/aapt2 link -I $A --manifest AndroidManifest.xml -o $T/a.apk $T/r.zip
# Java 11 and min-api 26 (Android 8): what the code needs, d8 turns the newer syntax into older calls. The user's own debug key: an update has to be
# signed with the same key as the installed app, so never throw that key away
javac -nowarn -Xlint:-options -source 11 -target 11 -cp $A -d $T/c src/io/github/fire18parrot/vrxview/*.java; $B/d8 --release --min-api 26 --lib $A --output $T $(find $T/c -name '*.class'); (cd $T && jar uf a.apk classes.dex)
$B/zipalign -f 4 $T/a.apk $T/b.apk; $B/apksigner sign --ks ~/.android/debug.keystore --ks-pass pass:android --out vrxview.apk $T/b.apk; rm -f vrxview.apk.idsig; ls -la vrxview.apk; $B/apksigner verify vrxview.apk && echo signed
