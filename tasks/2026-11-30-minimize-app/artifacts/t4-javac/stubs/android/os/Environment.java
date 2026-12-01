package android.os; import java.io.File;
public final class Environment {
  public static final String DIRECTORY_DOCUMENTS = "Documents";
  public static File getExternalStoragePublicDirectory(String type) { return new File("/sdcard/" + type); }
  public static boolean isExternalStorageLegacy() { return false; }
}
