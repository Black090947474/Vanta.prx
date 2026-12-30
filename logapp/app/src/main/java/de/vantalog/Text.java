package de.vantalog;

import java.net.ConnectException;
import java.net.NoRouteToHostException;
import java.net.SocketTimeoutException;
import java.net.UnknownHostException;

final class Text {
    private Text() { }

    static String error(Throwable e) {
        if (e instanceof ConnectException) return "Die PS4 nimmt keine Verbindung an. Ist der FTP-Server in GoldHEN an?";
        if (e instanceof SocketTimeoutException || e instanceof NoRouteToHostException) return "Die PS4 antwortet nicht. Stimmt die IP, und sind beide im selben WLAN?";
        if (e instanceof UnknownHostException) return "Diese Adresse gibt es nicht.";
        String m = e.getMessage();
        return m == null || m.isEmpty() ? e.getClass().getSimpleName() : m;
    }

    static int color(String line) {
        String s = line.toLowerCase(java.util.Locale.ROOT);
        if (s.contains("fail") || s.contains("abort") || s.contains("error") || s.contains("mismatch") || s.contains("truncated") || s.contains("bad vqh8")) return 0xFFFF7B7B;
        if (s.contains("match live") || s.contains("first action") || s.contains("first inject") || s.contains("ready:")) return 0xFF7BE0A0;
        if (s.startsWith("[kyas]")) return s.contains("nicht") || s.contains("kein ") ? 0xFFFF7B7B : 0xFFFF7AC8;
        if (s.contains("boost")) return 0xFFFFC46B;
        if (s.contains("[bot]")) return 0xFF9FB0FF;
        return 0xFFC9CDD8;
    }

    static String size(long b) {
        if (b >= 1 << 20) return String.format(java.util.Locale.GERMANY, "%.1f MB", b / 1048576.0);
        return b >= 1024 ? (b >> 10) + " KB" : b + " Bytes";
    }
}
