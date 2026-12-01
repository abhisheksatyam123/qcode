package android.content; import java.util.HashMap; import java.util.Map;
public class Intent { private String action; private final Map<String,Object> extras = new HashMap<>();
  public Intent() {} public Intent(Context c, Class<?> k) {} public Intent(Context c, Class<?> k, int x) {}
  public Intent setAction(String a){ action=a; return this; } public String getAction(){ return action; }
  public Intent putExtra(String k, Object v){ extras.put(k,v); return this; }
  public int getIntExtra(String k, int d){ Object v=extras.get(k); return v==null? d : (Integer)v; }
  public String getStringExtra(String k){ Object v=extras.get(k); return v==null? null : (String)v; } }
