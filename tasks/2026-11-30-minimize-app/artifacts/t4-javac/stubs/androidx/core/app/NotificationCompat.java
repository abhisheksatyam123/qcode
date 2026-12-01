package androidx.core.app; import android.app.Notification; import android.content.Context;
public class NotificationCompat { public static class Builder {
  public Builder(Context c, String ch){}
  public Builder setContentTitle(CharSequence s){return this;} public Builder setContentText(CharSequence s){return this;}
  public Builder setSmallIcon(int i){return this;} public Builder setContentIntent(android.app.PendingIntent p){return this;}
  public Builder setOngoing(boolean b){return this;} public Notification build(){ return new Notification(); } } }
