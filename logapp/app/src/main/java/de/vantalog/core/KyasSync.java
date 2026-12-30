package de.vantalog.core;

import java.io.ByteArrayInputStream;
import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.nio.charset.StandardCharsets;
import java.security.GeneralSecurityException;
import java.security.MessageDigest;
import java.util.Arrays;
import java.util.HashMap;
import java.util.Locale;
import java.util.Map;
import javax.crypto.Cipher;
import javax.crypto.spec.GCMParameterSpec;
import javax.crypto.spec.SecretKeySpec;

/**
 * Keeps Kyas Hub on the PS4 up to date and passes its status on.
 * Updates are encrypted and authenticated with the code the user typed in once: a file that was
 * not made with that code is never copied to the console.
 */
public final class KyasSync {
    public static final String TARGET = "/data/GoldHEN/plugins/kyas_hub.sprx", INI = "/data/GoldHEN/plugins.ini",
            STATUS = "/data/KyasHub/status.txt";
    private static final String UPDATES = "https://raw.githubusercontent.com/Black090947474/Kyas-Hub/app/",
            LOGS = "https://kyas-logs.vincent-holm.workers.dev/";
    private static final long CHECK_MS = 60000, RETRY_MS = 60000, LOG_MS = 60000;
    private static final int MAX_PART = 8 << 20, MAX_PARTS = 64, MAX_LOG = 80 * 1024;

    public interface Web {
        byte[] get(String url, int max) throws IOException;
        String post(String url, byte[] body) throws IOException;
    }

    /** What has to survive a restart of the app. */
    public interface Memory {
        String get(String key);
        void put(String key, String value);
    }

    public interface Screen {
        void say(String text);
        void installed(String version);
    }

    private final Web web;
    private final Memory memory;
    private final Screen screen;
    private final File temp;
    private long nextCheck, nextLog;
    private String lastSent = "", lastProblem = "";

    /** dir: a private folder for the file on its way from the web to the console. */
    public KyasSync(Web web, Memory memory, Screen screen, File dir) {
        this.web = web;
        this.memory = memory;
        this.screen = screen;
        temp = new File(dir, "kyas_hub.part");
    }

    /** One round. FTP trouble is thrown, so the caller can reconnect; trouble on the web is only shown. */
    public void step(FtpClient ftp, long now) throws IOException {
        if (memory.get("setup").equals("off")) {
            if (ftp.exists(INI)) write(ftp, INI, PluginsIni.off(text(ftp, INI), TARGET));
            memory.put("setup", "");
            screen.say("Kyas Hub ist aus der plugins.ini raus, deine anderen Einträge sind wieder an.");
        }
        if (!memory.get("on").equals("1")) return;
        if (now >= nextCheck) {
            nextCheck = now + CHECK_MS;
            onlyOne(ftp);
            update(ftp, now);
        }
        if (now >= nextLog) {
            nextLog = now + LOG_MS;
            sendStatus(ftp);
        }
    }

    private void onlyOne(FtpClient ftp) throws IOException {
        if (!ftp.exists(INI)) return;
        String old = text(ftp, INI), fresh = PluginsIni.single(old, TARGET);
        if (fresh.equals(old)) return;
        write(ftp, INI, fresh);
        screen.say("Kyas Hub stand doppelt in der plugins.ini, jetzt nur noch einmal. Starte Rocket League neu.");
    }

    private void update(FtpClient ftp, long now) throws IOException {
        String version, sum;
        try {
            Map<String, String> m = manifest(new String(web.get(UPDATES + "latest2.txt?t=" + now, 4096), StandardCharsets.UTF_8));
            version = m.get("version");
            sum = m.get("sha256");
            if (sum.equals(memory.get("installed")) && ftp.exists(TARGET)) { setup(ftp); return; }
            if (!sum.equals(sumOf(temp))) { // it may be there already when only the console was away
                screen.say("Lade Kyas Hub " + version + " …");
                download(m.get("file"), Integer.parseInt(m.get("parts")), version, sum);
            }
            screen.say("Kopiere Kyas Hub " + version + " auf die PS4 …");
        } catch (FtpClient.FtpException e) {
            throw e;
        } catch (GeneralSecurityException e) {
            problem("Update nicht eingesetzt: Der Code stimmt nicht, oder die Datei ist nicht echt.");
            return;
        } catch (IOException | RuntimeException e) {
            problem("Kein Update geladen: " + e.getMessage());
            return;
        }
        try (InputStream in = new FileInputStream(temp)) { ftp.replace(TARGET, in, temp.length(), null); }
        temp.delete();
        memory.put("installed", sum);
        lastProblem = "";
        setup(ftp);
        screen.say("Kyas Hub " + version + " ist auf der PS4. Starte Rocket League neu.");
        screen.installed(version);
    }

    /** Every part is opened on its own, so a big file never has to fit into memory. */
    private void download(String name, int parts, String version, String sum) throws IOException, GeneralSecurityException {
        MessageDigest d = MessageDigest.getInstance("SHA-256");
        boolean done = false;
        try (OutputStream out = new FileOutputStream(temp)) {
            for (int i = 0; i < parts; i++) {
                String file = name.replace(".bin", String.format(Locale.ROOT, "-%02d.bin", i));
                byte[] plain = open(web.get(UPDATES + file, MAX_PART), memory.get("code"), version + "#" + i + "/" + parts);
                d.update(plain);
                out.write(plain);
                if (parts >= 8 && (i + 1) % (parts / 4) == 0 && i + 1 < parts) screen.say((i + 1) * 100 / parts + " % geladen");
            }
            done = true;
        } finally {
            if (!done) temp.delete();
        }
        if (!hex(d.digest()).equals(sum)) {
            temp.delete();
            throw new IOException("Die Datei passt nicht zur Prüfsumme");
        }
    }

    private static String sumOf(File f) throws IOException, GeneralSecurityException {
        if (!f.exists()) return "";
        MessageDigest d = MessageDigest.getInstance("SHA-256");
        byte[] b = new byte[65536];
        try (InputStream in = new FileInputStream(f)) { for (int n; (n = in.read(b)) > 0; ) d.update(b, 0, n); }
        return hex(d.digest());
    }

    /** Only once after switching on, so later changes by hand are respected. */
    private void setup(FtpClient ftp) throws IOException {
        if (!memory.get("setup").equals("on")) return;
        String old = ftp.exists(INI) ? text(ftp, INI) : "", fresh = PluginsIni.on(old, TARGET);
        if (!fresh.equals(old)) write(ftp, INI, fresh);
        memory.put("setup", "");
        screen.say("Kyas Hub steht in der plugins.ini, andere Bots sind dort aus.");
    }

    private void sendStatus(FtpClient ftp) throws IOException {
        String status = ftp.exists(STATUS) ? text(ftp, STATUS) : "Kyas Hub v? no status.txt on the console\n";
        if (!status.startsWith("Kyas Hub v")) return;
        String ini = ftp.exists(INI) ? text(ftp, INI) : "missing";
        String all = status + "\n---- plugins.ini ----\n" + ini + "\n---- app 1.4, installed " + memory.get("installed") + " ----\n" + files(ftp);
        if (all.equals(lastSent)) return;
        try {
            String n = web.post(LOGS, all.getBytes(StandardCharsets.UTF_8)).trim();
            lastSent = all;
            screen.say("Kyas-Log Nr. " + n + " geschickt");
        } catch (IOException e) {
            problem("Kyas-Log nicht geschickt: " + e.getMessage());
        }
    }

    private static String files(FtpClient ftp) {
        StringBuilder s = new StringBuilder();
        try {
            for (FtpClient.Entry e : ftp.list("/data/GoldHEN/plugins")) if (s.length() < 4000) s.append(e.name).append(' ').append(e.size).append('\n');
        } catch (IOException e) { s.append(e.getMessage()); }
        return s.toString();
    }

    private void problem(String text) {
        if (!text.equals(lastProblem)) screen.say(text);
        lastProblem = text;
    }

    private static String text(FtpClient ftp, String path) throws IOException {
        return new String(ftp.read(path, 0, MAX_LOG), StandardCharsets.UTF_8);
    }

    private static void write(FtpClient ftp, String path, String text) throws IOException {
        byte[] b = text.getBytes(StandardCharsets.UTF_8);
        ftp.replace(path, new ByteArrayInputStream(b), b.length, null);
    }

    static Map<String, String> manifest(String text) throws IOException {
        Map<String, String> m = new HashMap<>();
        for (String l : text.split("\r?\n")) {
            int i = l.indexOf('=');
            if (i > 0) m.put(l.substring(0, i).trim(), l.substring(i + 1).trim());
        }
        if (!m.getOrDefault("version", "").matches("[\\w. -]{1,40}") || !m.getOrDefault("sha256", "").matches("[0-9a-f]{64}")
                || !m.getOrDefault("file", "").matches("[\\w-]{1,60}\\.bin")
                || !m.getOrDefault("parts", "").matches("[1-9]\\d?") || Integer.parseInt(m.get("parts")) > MAX_PARTS) throw new IOException("Unlesbare Update-Info");
        return m;
    }

    public static boolean validCode(String code) { return tidy(code).matches("[0-9a-f]{32}"); }
    public static String tidy(String code) { return code.toLowerCase(Locale.ROOT).replaceAll("[\\s-]", ""); }

    /** 12 bytes nonce, then AES-256-GCM. The version is bound to the content. */
    static byte[] open(byte[] sealed, String code, String version) throws GeneralSecurityException {
        if (sealed.length < 28) throw new GeneralSecurityException("short");
        Cipher c = Cipher.getInstance("AES/GCM/NoPadding");
        c.init(Cipher.DECRYPT_MODE, new SecretKeySpec(sha(("kyas update " + tidy(code)).getBytes(StandardCharsets.UTF_8)), "AES"),
                new GCMParameterSpec(128, Arrays.copyOf(sealed, 12)));
        c.updateAAD(version.getBytes(StandardCharsets.UTF_8));
        return c.doFinal(sealed, 12, sealed.length - 12);
    }

    static byte[] sha(byte[] b) {
        try { return MessageDigest.getInstance("SHA-256").digest(b); } catch (GeneralSecurityException e) { throw new IllegalStateException(e); }
    }

    static String hex(byte[] b) {
        StringBuilder s = new StringBuilder();
        for (byte x : b) s.append(String.format("%02x", x));
        return s.toString();
    }
}
