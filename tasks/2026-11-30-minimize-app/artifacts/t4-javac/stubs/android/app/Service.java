package android.app;
import android.content.*; import android.content.res.AssetManager; import android.os.IBinder; import java.io.File;
public class Service extends ContextWrapper {
  public static final int START_STICKY = 1;
  public static File FILES_DIR = new File("/tmp");
  public static AssetManager ASSETS = new AssetManager();
  public void onCreate() {}
  public int onStartCommand(Intent i, int f, int s) { return 0; }
  public IBinder onBind(Intent i) { return null; }
  public void startForeground(int id, Notification n) {}
  public void stopForeground(boolean b) {}
  public void stopSelf() {}
  public Context getApplicationContext() { return this; }
  public Object getSystemService(String name) { return null; }
  public AssetManager getAssets() { return ASSETS; }
  public File getFilesDir() { return FILES_DIR; }
}
