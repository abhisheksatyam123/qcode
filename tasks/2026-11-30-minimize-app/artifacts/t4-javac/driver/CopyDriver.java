import android.app.Service;
import android.content.res.AssetManager;
import com.qcode.android.QCodeServerService;
import java.io.*;
import java.lang.reflect.Method;
import java.nio.file.*;
import java.util.*;

public class CopyDriver {
  static Map<String,String> tree(Path root) throws IOException {
    Map<String,String> m = new TreeMap<>();
    try (var s = Files.walk(root)) {
      for (Path p : (Iterable<Path>) s::iterator) if (Files.isRegularFile(p))
        m.put(root.relativize(p).toString(), Long.toHexString(java.util.Arrays.hashCode(Files.readAllBytes(p))) + ":" + Files.size(p));
    }
    return m;
  }
  public static void main(String[] a) throws Exception {
    Path base = Paths.get(a[0]);            // scratch dir
    Path src = Paths.get(a[1]);             // apps/webui/src
    Path assets = base.resolve("assets");    // simulates merged APK assets (build output: no *.gz)
    Path filesDir = base.resolve("files");
    // simulate Gradle Sync with exclude '**/*.gz'
    Files.createDirectories(assets.resolve("webui"));
    try (var s = Files.walk(src)) {
      for (Path p : (Iterable<Path>) s::iterator) {
        if (Files.isDirectory(p)) continue;
        if (p.toString().endsWith(".gz")) continue;
        Path dst = assets.resolve("webui").resolve(src.relativize(p).toString());
        Files.createDirectories(dst.getParent());
        Files.copy(p, dst, StandardCopyOption.REPLACE_EXISTING);
      }
    }
    // stale previous-version install in filesDir (must be removed)
    Path stale = filesDir.resolve("webui");
    Files.createDirectories(stale.resolve("fonts/old"));
    Files.writeString(stale.resolve("stale-from-old-version.js"), "old");
    Files.writeString(stale.resolve("fonts/old/x.woff2"), "old");
    Files.writeString(stale.resolve("app.js.gz"), "stale gz from old install");

    Service.FILES_DIR = filesDir.toFile();
    AssetManager.ROOT = assets.toFile();
    QCodeServerService svc = new QCodeServerService();
    Method m = QCodeServerService.class.getDeclaredMethod("prepareWebUiAssets");
    m.setAccessible(true);

    Map<String,String> expected = new TreeMap<>();
    for (var e : tree(assets.resolve("webui")).entrySet()) expected.put(e.getKey(), e.getValue());
    for (int run = 1; run <= 2; run++) {
      String ret = (String) m.invoke(svc);
      Map<String,String> got = tree(filesDir.resolve("webui"));
      System.out.println("run " + run + " returned=" + ret + " files=" + got.size() + " expected=" + expected.size());
      System.out.println("  stale files gone: " + !Files.exists(filesDir.resolve("webui/stale-from-old-version.js")) + ", old fonts gone: " + !Files.exists(filesDir.resolve("webui/fonts/old")) + ", stale .gz gone: " + !Files.exists(filesDir.resolve("webui/app.js.gz")));
      System.out.println("  fonts/ui present: " + Files.isDirectory(filesDir.resolve("webui/fonts/ui")) + " (src has " + (Files.isDirectory(src.resolve("fonts/ui")) ? "fonts/ui" : "no fonts/ui") + ")");
      System.out.println("  tree identical to asset tree: " + expected.equals(got));
      if (!expected.equals(got)) { System.out.println("  MISMATCH"); System.exit(1); }
    }
    System.out.println("OK");
  }
}
