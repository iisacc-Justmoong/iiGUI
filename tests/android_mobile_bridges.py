"""Compile the Android bridges and compare their Java and JNI ABIs."""
import argparse
import os
from pathlib import Path
import re
import subprocess
import tempfile


def run(command, env=None):
    return subprocess.run([str(value) for value in command], check=True, text=True,
                          stdout=subprocess.PIPE, stderr=subprocess.PIPE, env=env).stdout


def verify(listing, native, method, signature):
    pattern = r"\b" + re.escape(method) + r"\([^\n]*\)[^\n]*;\s*descriptor: " + re.escape(signature) + r"\s"
    if not re.search(pattern, listing) or '"' + method + '"' not in native or '"' + signature + '"' not in native:
        raise AssertionError("Java and JNI signatures differ: " + method)


def main():
    parser = argparse.ArgumentParser()
    for argument in ("jar", "javac", "javap", "d8", "resources"):
        parser.add_argument("--" + argument, required=True, type=Path)
    args = parser.parse_args()
    root = Path(__file__).resolve().parents[1]
    source = root / "src" / "Platform"
    with tempfile.TemporaryDirectory(prefix=".mobile-bridges-", dir=args.resources) as temporary:
        temporary = Path(temporary)
        classes = temporary / "classes"
        dex = temporary / "dex"
        classes.mkdir();dex.mkdir()
        run([args.javac, "--release", "8", "-Xlint:-options", "-classpath", args.jar, "-d", classes,
             source / "AndroidDocumentPickerBridge.java", source / "AndroidSecondaryWindowBridge.java",
             source / "AndroidClipboardBridge.java", source / "AndroidClipboardProvider.java"])
        document = run([args.javap, "-s", "-private", "-classpath", classes, "com.iisacc.iigui.AndroidDocumentPickerBridge"])
        window = run([args.javap, "-s", "-private", "-classpath", classes, "com.iisacc.iigui.AndroidSecondaryWindowBridge"])
        clipboard = run([args.javap, "-s", "-private", "-classpath", classes, "com.iisacc.iigui.AndroidClipboardBridge"])
        window_session = run([args.javap, "-s", "-private", "-classpath", classes,
                              "com.iisacc.iigui.AndroidSecondaryWindowBridge$WindowSession"])
        doc_native = (source / "AndroidDocumentPickerNative.cpp").read_text(encoding="utf-8")
        win_native = (source / "AndroidSecondaryWindowNative.cpp").read_text(encoding="utf-8")
        clip_native = (source / "AndroidClipboardNative.cpp").read_text(encoding="utf-8")
        verify(document, doc_native, "nativeComplete", "(J[Ljava/lang/String;[Ljava/lang/String;[IZLjava/lang/String;)V")
        verify(document, doc_native, "start", "(Landroid/app/Activity;JILjava/lang/String;Ljava/lang/String;Ljava/lang/String;Ljava/lang/String;Ljava/lang/String;ZJZ)V")
        verify(window, win_native, "nativeEvent", "(JILandroid/view/Surface;Landroid/view/ViewGroup;IIIIFFFJLjava/lang/String;)V")
        verify(window, win_native, "nativeMotion", "(JIIIIIIIJFF[I[I[F)V")
        verify(window, win_native, "nativeKey", "(JIIIIIIIJ)V")
        verify(window, win_native, "create", "(Landroid/app/Activity;JIIIILjava/lang/String;)Lcom/iisacc/iigui/AndroidSecondaryWindowBridge$WindowSession;")
        verify(window_session, win_native, "start", "()V")
        verify(window_session, win_native, "close", "()V")
        verify(clipboard, clip_native, "read", "(Landroid/app/Activity;[Ljava/lang/String;)Lcom/iisacc/iigui/AndroidClipboardBridge$Result;")
        verify(clipboard, clip_native, "write", "(Landroid/app/Activity;Ljava/lang/String;Ljava/lang/String;[Ljava/lang/String;[[B)V")
        for name in ("AndroidDocumentPickerBridge", "AndroidSecondaryWindowBridge", "AndroidClipboardBridge", "AndroidClipboardProvider"):
            if "-keep class com.iisacc.iigui." + name not in (source / (name + ".pro")).read_text(encoding="utf-8"):
                raise AssertionError("The Android shrinker rule is missing: " + name)
        environment = os.environ.copy()
        environment["JAVA_HOME"] = str(args.javac.resolve().parent.parent)
        run([args.d8, "--min-api", "24", "--lib", args.jar, "--output", dex, *sorted(classes.rglob("*.class"))], environment)
        payload = (dex / "classes.dex").read_bytes()
        for name in (b"AndroidDocumentPickerBridge", b"AndroidSecondaryWindowBridge", b"AndroidClipboardBridge", b"AndroidClipboardProvider"):
            if name not in payload:
                raise AssertionError("The DEX omitted an Android mobile bridge")


if __name__ == "__main__":
    main()
