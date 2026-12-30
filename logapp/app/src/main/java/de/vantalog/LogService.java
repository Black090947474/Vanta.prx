package de.vantalog;

import android.app.Notification;
import android.app.NotificationChannel;
import android.app.NotificationManager;
import android.app.PendingIntent;
import android.app.Service;
import android.content.Context;
import android.content.Intent;
import android.content.pm.ServiceInfo;
import android.net.Uri;
import android.os.Build;
import android.os.IBinder;
import de.vantalog.core.FtpClient;
import de.vantalog.core.KyasSync;
import de.vantalog.core.LogTail;
import java.io.IOException;
import java.io.OutputStream;
import java.nio.charset.StandardCharsets;
import java.text.SimpleDateFormat;
import java.util.Date;
import java.util.Locale;

/** Keeps following the log while the phone screen is off. */
public final class LogService extends Service {
    private static final String CHANNEL = "log";
    private static final long POLL_MS = 3000, SAVE_MS = 30000;

    private volatile boolean stop;
    private volatile FtpClient current;
    private Thread worker;
    private long savedVersion = -1;

    static void start(Context c) { c.startForegroundService(new Intent(c, LogService.class)); }
    static void stop(Context c) { c.stopService(new Intent(c, LogService.class)); }

    @Override public IBinder onBind(Intent i) { return null; }

    @Override public int onStartCommand(Intent i, int flags, int id) {
        getSystemService(NotificationManager.class).createNotificationChannel(
                new NotificationChannel(CHANNEL, "Log-Verbindung", NotificationManager.IMPORTANCE_LOW));
        Notification n = new Notification.Builder(this, CHANNEL)
                .setSmallIcon(android.R.drawable.stat_sys_download)
                .setContentTitle("Vanta Log läuft")
                .setContentText("Liest das Log von der PS4 mit")
                .setContentIntent(PendingIntent.getActivity(this, 0, new Intent(this, MainActivity.class), PendingIntent.FLAG_IMMUTABLE))
                .setOngoing(true).build();
        if (Build.VERSION.SDK_INT >= 29) startForeground(1, n, ServiceInfo.FOREGROUND_SERVICE_TYPE_DATA_SYNC);
        else startForeground(1, n);
        if (worker == null) {
            LogStore.running = true;
            worker = new Thread(this::run, "log");
            worker.start();
        }
        return START_NOT_STICKY;
    }

    /** Android 15 ends this kind of service after six hours. */
    @Override public void onTimeout(int startId, int type) { stopSelf(); }

    @Override public void onDestroy() {
        stop = true;
        FtpClient c = current;
        if (c != null) c.abort();
        if (worker != null) worker.interrupt();
        super.onDestroy();
    }

    private void run() {
        Prefs prefs = new Prefs(this);
        LogTail tail = new LogTail(Prefs.DEFAULT_LOG);
        long lastSave = 0;
        KyasSync kyas = kyas(prefs);
        while (!stop) {
            LogStore.state("Verbinde mit " + prefs.host() + " …");
            try (FtpClient ftp = new FtpClient(prefs.host(), prefs.port())) {
                current = ftp;
                while (!stop) {
                    try {
                        LogStore.add(tail.poll(ftp));
                        LogStore.state("Verbunden");
                    } catch (FtpClient.FtpException e) {
                        if (e.code != 550) throw e;
                        LogStore.state(prefs.kyas("on").equals("1") ? "Verbunden" : "Verbunden, aber noch kein vanta.log da");
                    }
                    kyas.step(ftp, System.currentTimeMillis());
                    if (System.currentTimeMillis() - lastSave > SAVE_MS) {
                        save(prefs.target());
                        lastSave = System.currentTimeMillis();
                    }
                    Thread.sleep(POLL_MS);
                }
            } catch (InterruptedException e) {
                break;
            } catch (IOException | RuntimeException e) {
                if (!stop) LogStore.state("Getrennt: " + Text.error(e) + " Neuer Versuch …");
            }
            current = null;
            try { if (!stop) Thread.sleep(POLL_MS); } catch (InterruptedException e) { break; }
        }
        Thread.interrupted();
        save(prefs.target());
        LogStore.running = false;
        LogStore.state("Gestoppt");
    }

    private KyasSync kyas(Prefs prefs) {
        return new KyasSync(new HttpWeb(), new KyasSync.Memory() {
            @Override public String get(String key) { return prefs.kyas(key); }
            @Override public void put(String key, String value) { prefs.kyas(key, value); }
        }, new KyasSync.Screen() {
            @Override public void say(String text) { LogStore.add(java.util.List.of("[kyas] " + text)); }
            @Override public void installed(String version) {
                NotificationManager m = getSystemService(NotificationManager.class);
                m.createNotificationChannel(new NotificationChannel("kyas", "Kyas-Hub-Updates", NotificationManager.IMPORTANCE_DEFAULT));
                m.notify(2, new Notification.Builder(LogService.this, "kyas")
                        .setSmallIcon(android.R.drawable.stat_sys_download_done)
                        .setContentTitle("Kyas Hub " + version + " ist auf der PS4")
                        .setContentText("Starte Rocket League neu, dann läuft die neue Version.")
                        .setAutoCancel(true).build());
            }
        }, getCacheDir());
    }

    private void save(Uri target) {
        long version = LogStore.version();
        if (target == null || version == savedVersion) return;
        try (OutputStream out = getContentResolver().openOutputStream(target, "wt")) {
            if (out == null) throw new IOException("Datei nicht erreichbar");
            String head = "Vanta Log, gespeichert " + new SimpleDateFormat("dd.MM.yyyy HH:mm:ss", Locale.GERMANY).format(new Date());
            out.write((head + "\n\n" + String.join("\n", LogStore.copy()) + "\n").getBytes(StandardCharsets.UTF_8));
            savedVersion = version;
            LogStore.drive("Gespeichert " + new SimpleDateFormat("HH:mm:ss", Locale.GERMANY).format(new Date()));
        } catch (IOException | RuntimeException e) {
            LogStore.drive("Speichern fehlgeschlagen: " + Text.error(e));
        }
    }
}
