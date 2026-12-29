package de.vantalog;

import android.os.Handler;
import android.os.Looper;
import java.util.ArrayList;
import java.util.List;

/** Holds the last lines and the state for service and screen. All callbacks run on the main thread. */
final class LogStore {
    interface Listener { void onChange(); }

    private static final int MAX = 6000;
    private static final Handler MAIN = new Handler(Looper.getMainLooper());
    private static final List<String> LINES = new ArrayList<>();
    private static volatile Listener listener;
    static volatile boolean running;
    static volatile String state = "Nicht verbunden", drive = "";
    private static long version;

    private LogStore() { }

    static void add(List<String> lines) {
        if (lines.isEmpty()) return;
        synchronized (LINES) {
            LINES.addAll(lines);
            if (LINES.size() > MAX) LINES.subList(0, LINES.size() - MAX).clear();
            version++;
        }
        changed();
    }

    static List<String> copy() { synchronized (LINES) { return new ArrayList<>(LINES); } }
    static long version() { synchronized (LINES) { return version; } }
    static void clear() { synchronized (LINES) { LINES.clear(); version++; } changed(); }
    static void state(String s) { state = s; changed(); }
    static void drive(String s) { drive = s; changed(); }
    static void listen(Listener l) { listener = l; }

    static void changed() {
        MAIN.post(() -> { Listener l = listener; if (l != null) l.onChange(); });
    }
}
