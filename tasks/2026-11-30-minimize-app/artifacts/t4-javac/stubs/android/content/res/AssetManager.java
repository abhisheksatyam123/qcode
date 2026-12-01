package android.content.res;
import java.io.*; import java.nio.file.*;
// Fake AssetManager backed by a host directory. Mirrors Android semantics: list() of a file or
// a missing path returns an empty array; open() of a file returns its stream.
public class AssetManager {
  public static File ROOT = new File("/tmp");
  public String[] list(String p) throws IOException {
    File f = new File(ROOT, p); String[] names = f.isDirectory() ? f.list() : null;
    if (names == null) return new String[0]; java.util.Arrays.sort(names); return names; }
  public InputStream open(String p) throws IOException { return new FileInputStream(new File(ROOT, p)); }
}
