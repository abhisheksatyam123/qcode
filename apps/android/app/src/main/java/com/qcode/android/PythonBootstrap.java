package com.qcode.android;

import android.content.Context;
import android.content.res.AssetManager;
import android.system.Os;
import android.util.Log;

import java.io.File;
import java.io.FileOutputStream;
import java.io.InputStream;
import java.io.OutputStream;

/** Extracts bundled aarch64 python into filesDir/bin (+ libs) for BashTool. */
public final class PythonBootstrap {
    private static final String TAG = "PythonBootstrap";
    // Bump when the asset layout / RUNPATH packaging changes so we re-extract.
    private static final String STAMP = "python-rpath-origin-2";

    // Libraries the interpreter loads directly; shipped in jniLibs (nativeLibraryDir), not assets.
    private static final String[] NATIVE_LIBS = {"libpython3.14.so", "libandroid-support.so"};

    // Unversioned / alias names -> SONAME file shipped in assets/python/lib (relative symlinks).
    private static final String[][] LIB_ALIASES = {
            {"libbz2.so", "libbz2.so.1.0"},
            {"libcrypto.so", "libcrypto.so.3"},
            {"libexpat.so", "libexpat.so.1"},
            {"liblzma.so", "liblzma.so.5"},
            {"libncursesw.so", "libncursesw.so.6"},
            {"libtinfo.so", "libncursesw.so.6"},
            {"libtinfo.so.6", "libncursesw.so.6"},
            {"libpanelw.so", "libpanelw.so.6"},
            {"libreadline.so", "libreadline.so.8"},
            {"libssl.so", "libssl.so.3"},
            {"libz.so", "libz.so.1"},
            {"libzstd.so", "libzstd.so.1"},
    };

    private PythonBootstrap() {}

    public static void install(Context context) {
        File stamp = new File(context.getFilesDir(), "bin/.qcode-python-stamp");
        File python = new File(context.getFilesDir(), "bin/python3");
        File libDir = new File(context.getFilesDir(), "lib");
        if (python.exists() && python.canExecute() && stamp.exists()
                && STAMP.equals(readStamp(stamp))) {
            // nativeLibraryDir can change across app updates, so relink on every start.
            linkNativeLibs(context, libDir);
            ensureExecutableTree(libDir);
            return;
        }
        File binDir = new File(context.getFilesDir(), "bin");
        binDir.mkdirs();
        libDir.mkdirs();
        try {
            // Drop .so files (incl. duplicate copies and aliases) from older installs first.
            removeStaleLibs(libDir);
            copyAssetTree(context.getAssets(), "python", context.getFilesDir());
            File extracted = new File(binDir, "python3");
            if (extracted.exists()) {
                //noinspection ResultOfMethodCallIgnored
                extracted.setExecutable(true, false);
            }
            File alias = new File(binDir, "python");
            if (!alias.exists() && extracted.exists()) {
                try (InputStream in = new java.io.FileInputStream(extracted);
                     OutputStream out = new FileOutputStream(alias)) {
                    byte[] buf = new byte[8192];
                    int n;
                    while ((n = in.read(buf)) >= 0) {
                        out.write(buf, 0, n);
                    }
                }
                //noinspection ResultOfMethodCallIgnored
                alias.setExecutable(true, false);
            }
            ensureExecutableTree(binDir);
            linkNativeLibs(context, libDir);
            ensureExecutableTree(libDir);
            writeStamp(stamp, STAMP);
            Log.i(TAG, "Python bootstrap complete: " + extracted.getAbsolutePath());
        } catch (Exception e) {
            Log.w(TAG, "Python bootstrap skipped/failed", e);
        }
    }

    /** Deletes stale top-level lib/*.so* files and symlinks; lib/python3.14 is kept. */
    private static void removeStaleLibs(File libDir) {
        File[] children = libDir.listFiles();
        if (children == null) {
            return;
        }
        for (File child : children) {
            String name = child.getName();
            if (!child.isDirectory() && (name.endsWith(".so") || name.contains(".so."))) {
                //noinspection ResultOfMethodCallIgnored
                child.delete();
            }
        }
    }

    /**
     * Links NATIVE_LIBS from nativeLibraryDir and the SONAME aliases into lib/.
     * Failures are logged per link; the rest of the bootstrap still runs.
     */
    private static void linkNativeLibs(Context context, File libDir) {
        libDir.mkdirs();
        String nativeDir = context.getApplicationInfo().nativeLibraryDir;
        if (nativeDir != null) {
            for (String name : NATIVE_LIBS) {
                File src = new File(nativeDir, name);
                if (!src.exists()) {
                    Log.w(TAG, "native lib missing: " + src.getAbsolutePath());
                    continue;
                }
                try {
                    replaceSymlink(src.getAbsolutePath(), new File(libDir, name));
                } catch (Exception e) {
                    Log.w(TAG, "symlink failed: " + name, e);
                }
            }
        }
        for (String[] alias : LIB_ALIASES) {
            if (!new File(libDir, alias[1]).exists()) {
                continue;
            }
            try {
                replaceSymlink(alias[1], new File(libDir, alias[0]));
            } catch (Exception e) {
                Log.w(TAG, "symlink failed: " + alias[0], e);
            }
        }
    }

    private static void replaceSymlink(String target, File link) throws Exception {
        // File.delete() unlinks the link itself (does not follow it); no-op if absent.
        //noinspection ResultOfMethodCallIgnored
        link.delete();
        Os.symlink(target, link.getAbsolutePath());
    }

    private static String readStamp(File stamp) {
        try (InputStream in = new java.io.FileInputStream(stamp)) {
            byte[] buf = new byte[128];
            int n = in.read(buf);
            return n > 0 ? new String(buf, 0, n).trim() : "";
        } catch (Exception e) {
            return "";
        }
    }

    private static void writeStamp(File stamp, String value) throws Exception {
        File parent = stamp.getParentFile();
        if (parent != null) {
            parent.mkdirs();
        }
        try (OutputStream out = new FileOutputStream(stamp)) {
            out.write(value.getBytes());
        }
    }

    private static void ensureExecutableTree(File root) {
        if (root == null || !root.exists()) {
            return;
        }
        File[] children = root.listFiles();
        if (children == null) {
            return;
        }
        for (File child : children) {
            if (child.isDirectory()) {
                ensureExecutableTree(child);
            } else {
                // Shared libs and interpreters need owner rwx for Android's linker.
                //noinspection ResultOfMethodCallIgnored
                child.setReadable(true, false);
                //noinspection ResultOfMethodCallIgnored
                child.setExecutable(true, false);
            }
        }
    }

    private static void copyAssetTree(AssetManager assets, String src, File destRoot)
            throws Exception {
        String[] children = assets.list(src);
        if (children == null) {
            return;
        }
        if (children.length == 0) {
            // leaf file
            File outFile = new File(destRoot, src);
            File parent = outFile.getParentFile();
            if (parent != null) {
                parent.mkdirs();
            }
            try (InputStream in = assets.open(src);
                 OutputStream out = new FileOutputStream(outFile)) {
                byte[] buf = new byte[8192];
                int n;
                while ((n = in.read(buf)) >= 0) {
                    out.write(buf, 0, n);
                }
            }
            return;
        }
        for (String child : children) {
            String childPath = src + "/" + child;
            String[] grand = assets.list(childPath);
            if (grand != null && grand.length > 0) {
                copyAssetTree(assets, childPath, destRoot);
            } else {
                String relative = childPath.substring("python/".length());
                File outFile = new File(destRoot, relative);
                File parent = outFile.getParentFile();
                if (parent != null) {
                    parent.mkdirs();
                }
                try (InputStream in = assets.open(childPath);
                     OutputStream out = new FileOutputStream(outFile)) {
                    byte[] buf = new byte[8192];
                    int n;
                    while ((n = in.read(buf)) >= 0) {
                        out.write(buf, 0, n);
                    }
                }
                if (relative.startsWith("bin/") || relative.startsWith("lib/")) {
                    //noinspection ResultOfMethodCallIgnored
                    outFile.setReadable(true, false);
                    //noinspection ResultOfMethodCallIgnored
                    outFile.setExecutable(true, false);
                }
            }
        }
    }
}
