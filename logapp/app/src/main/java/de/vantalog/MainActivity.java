package de.vantalog;

import android.Manifest;
import android.app.Activity;
import android.app.AlertDialog;
import android.content.ActivityNotFoundException;
import android.content.Intent;
import android.database.Cursor;
import android.graphics.Typeface;
import android.graphics.drawable.GradientDrawable;
import android.net.Uri;
import android.os.Build;
import android.os.Bundle;
import android.provider.OpenableColumns;
import android.text.InputType;
import android.view.Gravity;
import android.view.View;
import android.view.ViewGroup;
import android.view.WindowInsets;
import android.widget.AbsListView;
import android.widget.BaseAdapter;
import android.widget.Button;
import android.widget.EditText;
import android.widget.LinearLayout;
import android.widget.ListView;
import android.widget.TextView;
import android.widget.Toast;
import de.vantalog.core.FtpClient;
import de.vantalog.core.KyasSync;
import java.io.FileNotFoundException;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.util.ArrayList;
import java.util.List;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;

public final class MainActivity extends Activity {
    private static final int PICK_TARGET = 1, PICK_UPLOAD = 2, SAVE_FILE = 3;
    private static final int FG = 0xFFE8EAF2, DIM = 0xFF9AA0B0, CARD = 0xFF1A1D26, ACCENT = 0xFF7C8CFF;

    private interface Job { void run(FtpClient ftp) throws IOException; }

    private final ExecutorService files = Executors.newSingleThreadExecutor();
    private Prefs prefs;
    private EditText host, port;
    private TextView state, drive, path, work;
    private Button connect, kyas, tabLog, tabFiles;
    private View logPage, filePage;
    private ListView logList;
    private List<String> lines = new ArrayList<>();
    private List<FtpClient.Entry> entries = new ArrayList<>();
    private String dir = "/data/GoldHEN", pending;
    private boolean busy;

    private final BaseAdapter logAdapter = new BaseAdapter() {
        @Override public int getCount() { return lines.size(); }
        @Override public Object getItem(int i) { return lines.get(i); }
        @Override public long getItemId(int i) { return i; }
        @Override public View getView(int i, View old, ViewGroup parent) {
            TextView t = (TextView) old;
            if (t == null) {
                t = text("", 12, FG);
                t.setTypeface(Typeface.MONOSPACE);
                t.setPadding(dp(4), dp(3), dp(4), dp(3));
            }
            t.setText(lines.get(i));
            t.setTextColor(Text.color(lines.get(i)));
            return t;
        }
    };
    private final BaseAdapter fileAdapter = new BaseAdapter() {
        @Override public int getCount() { return entries.size(); }
        @Override public Object getItem(int i) { return entries.get(i); }
        @Override public long getItemId(int i) { return i; }
        @Override public View getView(int i, View old, ViewGroup parent) {
            TextView t = old == null ? text("", 16, FG) : (TextView) old;
            t.setMinHeight(dp(48));
            t.setGravity(Gravity.CENTER_VERTICAL);
            FtpClient.Entry e = entries.get(i);
            t.setText(e.dir ? "📁  " + e.name : e.name + "   (" + Text.size(e.size) + ")");
            return t;
        }
    };

    @Override protected void onCreate(Bundle saved) {
        super.onCreate(saved);
        prefs = new Prefs(this);
        if (saved != null) { pending = saved.getString("pending"); dir = saved.getString("dir", dir); }
        buildUi();
        show(true);
        if (Build.VERSION.SDK_INT >= 33) requestPermissions(new String[]{Manifest.permission.POST_NOTIFICATIONS}, 0);
    }

    @Override protected void onSaveInstanceState(Bundle out) {
        super.onSaveInstanceState(out);
        out.putString("pending", pending);
        out.putString("dir", dir);
    }

    @Override protected void onStart() { super.onStart(); LogStore.listen(this::refresh); refresh(); }
    @Override protected void onStop() { LogStore.listen(null); super.onStop(); }
    @Override protected void onDestroy() { files.shutdown(); super.onDestroy(); }

    // ---- Oberfläche ----

    private void buildUi() {
        LinearLayout root = column();
        root.setPadding(dp(16), dp(12), dp(16), dp(12));
        root.setOnApplyWindowInsetsListener((v, in) -> {
            if (Build.VERSION.SDK_INT >= 30) {
                android.graphics.Insets b = in.getInsets(WindowInsets.Type.systemBars() | WindowInsets.Type.ime());
                v.setPadding(dp(16), b.top + dp(12), dp(16), b.bottom + dp(12));
            }
            return in;
        });

        LinearLayout server = row();
        host = field("IP der PS4, z. B. 192.168.2.50", InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_VARIATION_URI);
        host.setText(prefs.host());
        port = field("Port", InputType.TYPE_CLASS_NUMBER);
        port.setText(String.valueOf(prefs.port()));
        server.addView(host, weight(3));
        server.addView(port, weight(1));
        root.addView(server);

        connect = button("Verbinden", v -> toggle());
        root.addView(connect, full());
        kyas = button("", v -> kyas());
        root.addView(kyas, full());
        state = text("", 14, DIM);
        root.addView(state);

        LinearLayout tabs = row();
        tabLog = button("Log", v -> show(true));
        tabFiles = button("Dateien", v -> show(false));
        tabs.addView(tabLog, weight(1));
        tabs.addView(tabFiles, weight(1));
        root.addView(tabs);

        LinearLayout log = column();
        LinearLayout actions = row();
        actions.addView(button("In Drive speichern", v -> pickTarget()), weight(2));
        actions.addView(button("Leeren", v -> LogStore.clear()), weight(1));
        log.addView(actions);
        drive = text("", 13, DIM);
        log.addView(drive);
        logList = list(logAdapter);
        logList.setTranscriptMode(AbsListView.TRANSCRIPT_MODE_NORMAL);
        log.addView(logList, fill());
        logPage = log;
        root.addView(log, fill());

        LinearLayout f = column();
        path = text(dir, 14, DIM);
        f.addView(path);
        LinearLayout fa = row();
        fa.addView(button("Zurück", v -> up()), weight(1));
        fa.addView(button("Neu laden", v -> load(dir)), weight(1));
        fa.addView(button("Hochladen", v -> { pending = null; pickUpload(); }), weight(1));
        f.addView(fa);
        work = text("", 14, ACCENT);
        f.addView(work);
        ListView fl = list(fileAdapter);
        fl.setOnItemClickListener((a, v, i, id) -> open(entries.get(i)));
        f.addView(fl, fill());
        filePage = f;
        root.addView(f, fill());
        setContentView(root);
    }

    private void show(boolean log) {
        logPage.setVisibility(log ? View.VISIBLE : View.GONE);
        filePage.setVisibility(log ? View.GONE : View.VISIBLE);
        tabLog.setTextColor(log ? ACCENT : FG);
        tabFiles.setTextColor(log ? FG : ACCENT);
        if (!log && entries.isEmpty() && !prefs.host().isEmpty()) load(dir);
    }

    private void refresh() {
        connect.setText(LogStore.running ? "Trennen" : "Verbinden");
        kyas.setText(prefs.kyas("on").equals("1") ? "Kyas-Automatik ist an" : "Kyas-Automatik einschalten");
        state.setText(LogStore.state);
        drive.setText(prefs.target() == null ? "Noch keine Drive-Datei gewählt" : LogStore.drive.isEmpty() ? "Drive-Datei gewählt" : LogStore.drive);
        lines = LogStore.copy();
        logAdapter.notifyDataSetChanged();
    }

    // ---- Verbindung ----

    private boolean readServer() {
        String h = host.getText().toString().trim();
        int p;
        try { p = Integer.parseInt(port.getText().toString().trim()); } catch (NumberFormatException e) { p = 0; }
        if (h.isEmpty() || p < 1 || p > 65535) { toast("Trag erst die IP der PS4 und den Port ein"); return false; }
        prefs.server(h, p);
        return true;
    }

    private void toggle() {
        if (LogStore.running) { LogService.stop(this); return; }
        if (readServer()) LogService.start(this);
    }

    private void kyas() {
        if (prefs.kyas("on").equals("1")) {
            new AlertDialog.Builder(this).setTitle("Kyas-Automatik ausschalten?")
                    .setMessage("Es kommen keine Updates mehr und es wird kein Log mehr geschickt. Kyas Hub kommt aus der plugins.ini raus, und die Bots, die die App dort ausgeschaltet hat, sind wieder an.")
                    .setNegativeButton("Abbrechen", null)
                    .setPositiveButton("Ausschalten", (d, w) -> { prefs.kyas("on", ""); prefs.kyas("setup", "off"); run(); }).show();
            return;
        }
        EditText code = field("Code", InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_FLAG_NO_SUGGESTIONS);
        code.setText(prefs.kyas("code"));
        new AlertDialog.Builder(this).setTitle("Kyas-Automatik einschalten").setView(code)
                .setMessage("Solange die App verbunden ist, macht sie das von selbst:\n\n"
                        + "• neue Versionen von Kyas Hub auf die PS4 kopieren\n"
                        + "• einmal: Kyas Hub in die plugins.ini eintragen und VantaRL dort ausschalten. Das Original bleibt als .bak\n"
                        + "• Status von Kyas Hub und die plugins.ini an deinen Log-Server schicken\n\nFüg hier deinen Code ein:")
                .setNegativeButton("Abbrechen", null)
                .setPositiveButton("Einschalten", (d, w) -> {
                    if (!KyasSync.validCode(code.getText().toString())) { toast("Der Code stimmt nicht. Er hat 32 Zeichen."); return; }
                    prefs.kyas("code", KyasSync.tidy(code.getText().toString()));
                    prefs.kyas("setup", "on");
                    prefs.kyas("on", "1");
                    run();
                }).show();
    }

    private void run() {
        if (!LogStore.running && readServer()) LogService.start(this);
        refresh();
    }

    // ---- Dateien ----

    private void ftp(String what, Job job, Runnable done) {
        if (busy) { toast("Warte, bis die Übertragung fertig ist"); return; }
        if (!readServer()) return;
        busy = true;
        work.setText(what);
        String h = prefs.host();
        int p = prefs.port();
        files.execute(() -> {
            String error = null;
            try (FtpClient ftp = new FtpClient(h, p)) { job.run(ftp); }
            catch (IOException | RuntimeException e) { error = Text.error(e); }
            String result = error;
            runOnUiThread(() -> {
                busy = false;
                if (isDestroyed()) return;
                work.setText(result == null ? "" : result);
                if (result == null && done != null) done.run();
            });
        });
    }

    private void load(String to) {
        List<FtpClient.Entry> found = new ArrayList<>();
        ftp("Lade " + to + " …", c -> found.addAll(c.list(to)), () -> {
            dir = to;
            entries = found;
            path.setText(to);
            fileAdapter.notifyDataSetChanged();
        });
    }

    private String child(String name) { return dir.endsWith("/") ? dir + name : dir + "/" + name; }

    private void up() {
        int i = dir.lastIndexOf('/');
        load(i <= 0 ? "/" : dir.substring(0, i));
    }

    private void open(FtpClient.Entry e) {
        String full = child(e.name);
        if (e.dir) { load(full); return; }
        boolean backup = e.name.endsWith(".bak");
        String[] options = backup ? new String[]{"Aufs Handy speichern", "Original wiederherstellen"}
                : new String[]{"Aufs Handy speichern", "Durch andere Datei ersetzen"};
        new AlertDialog.Builder(this).setTitle(e.name).setItems(options, (d, which) -> {
            if (which == 0) { pending = full; saveAs(e.name); }
            else if (backup) restore(full.substring(0, full.length() - 4));
            else { pending = full; pickUpload(); }
        }).show();
    }

    private void restore(String target) {
        new AlertDialog.Builder(this).setTitle("Original wiederherstellen?")
                .setMessage("Die aktuelle Datei wird durch die Sicherung ersetzt. Schließ vorher Rocket League.\n\n" + target)
                .setNegativeButton("Abbrechen", null)
                .setPositiveButton("Wiederherstellen", (d, w) -> ftp("Stelle wieder her …", c -> c.restore(target), () -> { toast("Original ist wieder da"); load(dir); }))
                .show();
    }

    private void upload(Uri source) {
        String name = null;
        long size = -1;
        try (Cursor c = getContentResolver().query(source, null, null, null, null)) {
            if (c != null && c.moveToFirst()) {
                int n = c.getColumnIndex(OpenableColumns.DISPLAY_NAME), s = c.getColumnIndex(OpenableColumns.SIZE);
                if (n >= 0) name = c.getString(n);
                if (s >= 0 && !c.isNull(s)) size = c.getLong(s);
            }
        } catch (RuntimeException e) { toast(Text.error(e)); return; }
        if (name == null || name.contains("/")) { toast("Dateiname nicht lesbar"); return; }
        String target = pending != null ? pending : child(name);
        pending = null;
        long bytes = size;
        new AlertDialog.Builder(this).setTitle("Auf die PS4 kopieren?")
                .setMessage(name + (bytes >= 0 ? " (" + Text.size(bytes) + ")" : "") + "\n→ " + target
                        + "\n\nGibt es die Datei schon, bleibt das Original als .bak erhalten. Schließ vorher Rocket League.")
                .setNegativeButton("Abbrechen", null)
                .setPositiveButton("Kopieren", (d, w) -> ftp("Kopiere …", c -> {
                    try (InputStream in = getContentResolver().openInputStream(source)) {
                        if (in == null) throw new FileNotFoundException("Datei nicht lesbar");
                        c.replace(target, in, bytes, progress(bytes));
                    }
                }, () -> { toast("Fertig kopiert"); load(dir); })).show();
    }

    private FtpClient.Progress progress(long total) {
        long[] last = {0};
        return done -> {
            long now = System.currentTimeMillis();
            if (now - last[0] < 300) return;
            last[0] = now;
            String t = total > 0 ? done * 100 / total + " %  von " + Text.size(total) : Text.size(done);
            runOnUiThread(() -> work.setText("Übertrage: " + t));
        };
    }

    private void download(String source, Uri target) {
        ftp("Lade herunter …", c -> {
            long size = c.size(source);
            try (OutputStream out = getContentResolver().openOutputStream(target, "wt")) {
                if (out == null) throw new FileNotFoundException("Ziel nicht beschreibbar");
                c.download(source, out, progress(size));
            }
        }, () -> toast("Gespeichert"));
    }

    // ---- Android-Dateiauswahl ----

    private void pickTarget() {
        Intent i = new Intent(Intent.ACTION_CREATE_DOCUMENT).addCategory(Intent.CATEGORY_OPENABLE).setType("text/plain");
        start(i.putExtra(Intent.EXTRA_TITLE, "vanta_log.txt"), PICK_TARGET);
    }

    private void pickUpload() {
        start(new Intent(Intent.ACTION_OPEN_DOCUMENT).addCategory(Intent.CATEGORY_OPENABLE).setType("*/*"), PICK_UPLOAD);
    }

    private void saveAs(String name) {
        Intent i = new Intent(Intent.ACTION_CREATE_DOCUMENT).addCategory(Intent.CATEGORY_OPENABLE).setType("application/octet-stream");
        start(i.putExtra(Intent.EXTRA_TITLE, name), SAVE_FILE);
    }

    private void start(Intent i, int code) {
        try { startActivityForResult(i, code); } catch (ActivityNotFoundException e) { toast("Keine Datei-App gefunden"); }
    }

    @Override protected void onActivityResult(int code, int result, Intent data) {
        super.onActivityResult(code, result, data);
        Uri uri = result == RESULT_OK && data != null ? data.getData() : null;
        if (uri == null) return;
        if (code == PICK_TARGET) {
            try {
                getContentResolver().takePersistableUriPermission(uri, Intent.FLAG_GRANT_WRITE_URI_PERMISSION);
            } catch (SecurityException e) {
                toast("Dieser Speicherort gilt nur, bis die App beendet wird");
            }
            prefs.target(uri);
            LogStore.drive("");
        } else if (code == PICK_UPLOAD) {
            upload(uri);
        } else if (code == SAVE_FILE && pending != null) {
            String source = pending;
            pending = null;
            download(source, uri);
        }
    }

    // ---- Bausteine ----

    private int dp(int v) { return Math.round(v * getResources().getDisplayMetrics().density); }
    private void toast(String s) { Toast.makeText(this, s, Toast.LENGTH_LONG).show(); }

    private LinearLayout column() { LinearLayout l = new LinearLayout(this); l.setOrientation(LinearLayout.VERTICAL); return l; }
    private LinearLayout row() { LinearLayout l = new LinearLayout(this); l.setGravity(Gravity.CENTER_VERTICAL); return l; }

    private TextView text(String s, int sp, int color) {
        TextView t = new TextView(this);
        t.setText(s);
        t.setTextSize(sp);
        t.setTextColor(color);
        t.setPadding(dp(4), dp(4), dp(4), dp(4));
        return t;
    }

    private EditText field(String hint, int type) {
        EditText e = new EditText(this);
        e.setHint(hint);
        e.setInputType(type);
        e.setSingleLine();
        e.setTextColor(FG);
        e.setHintTextColor(DIM);
        return e;
    }

    private Button button(String s, View.OnClickListener l) {
        Button b = new Button(this);
        b.setText(s);
        b.setAllCaps(false);
        b.setTextColor(FG);
        b.setStateListAnimator(null);
        GradientDrawable g = new GradientDrawable();
        g.setColor(CARD);
        g.setCornerRadius(dp(10));
        b.setBackground(new android.graphics.drawable.RippleDrawable(android.content.res.ColorStateList.valueOf(0x337C8CFF), g, null));
        b.setMinHeight(dp(48));
        b.setOnClickListener(l);
        return b;
    }

    private ListView list(BaseAdapter a) {
        ListView v = new ListView(this);
        v.setAdapter(a);
        v.setDividerHeight(0);
        return v;
    }

    private LinearLayout.LayoutParams weight(float w) {
        LinearLayout.LayoutParams p = new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, w);
        p.setMargins(dp(3), dp(3), dp(3), dp(3));
        return p;
    }
    private LinearLayout.LayoutParams full() {
        LinearLayout.LayoutParams p = new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        p.setMargins(dp(3), dp(3), dp(3), dp(3));
        return p;
    }
    private LinearLayout.LayoutParams fill() { return new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, 0, 1); }
}
