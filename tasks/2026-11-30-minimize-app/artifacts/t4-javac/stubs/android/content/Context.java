package android.content; import java.io.File; import android.content.res.AssetManager;
public abstract class Context {
  public static final String NOTIFICATION_SERVICE = "notification";
  public ComponentName startService(Intent i) { return null; }
  public ComponentName startForegroundService(Intent i) { return null; }
  public File getFilesDir() { return null; }
  public AssetManager getAssets() { return null; }
  public Context getApplicationContext() { return this; }
  public Object getSystemService(String n) { return null; }
}
