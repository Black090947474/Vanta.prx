package de.vantalog;

import android.content.Context;
import android.content.SharedPreferences;
import android.net.Uri;

final class Prefs {
    static final String DEFAULT_LOG = "/data/GoldHEN/vanta.log";
    private final SharedPreferences p;

    Prefs(Context c) { p = c.getSharedPreferences("vantalog", Context.MODE_PRIVATE); }

    String host() { return p.getString("host", ""); }
    int port() { return p.getInt("port", 2121); }
    void server(String host, int port) { p.edit().putString("host", host).putInt("port", port).apply(); }
    /** Settings of the Kyas automation, see KyasSync. */
    String kyas(String key) { return p.getString("kyas." + key, ""); }
    void kyas(String key, String value) { p.edit().putString("kyas." + key, value).apply(); }
    Uri target() { String s = p.getString("target", null); return s == null ? null : Uri.parse(s); }
    void target(Uri u) { p.edit().putString("target", u == null ? null : u.toString()).apply(); }
}
