package de.vantalog.core;

import java.io.BufferedInputStream;
import java.io.ByteArrayOutputStream;
import java.io.Closeable;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.net.InetSocketAddress;
import java.net.Socket;
import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import java.util.List;
import java.util.regex.Matcher;
import java.util.regex.Pattern;

/** Small passive-mode FTP client for the GoldHEN server. Not thread-safe. */
public final class FtpClient implements Closeable {
    public static final class FtpException extends IOException {
        private static final long serialVersionUID = 1;
        public final int code;
        FtpException(int code, String text) { super(text); this.code = code; }
    }

    public static final class Entry {
        public final String name;
        public final boolean dir;
        public final long size;
        public Entry(String name, boolean dir, long size) { this.name = name; this.dir = dir; this.size = size; }
    }

    public interface Progress { void at(long bytes); }

    private static final int CONNECT_MS = 5000, READ_MS = 15000;
    private static final Pattern PASV = Pattern.compile("(\\d+),(\\d+),(\\d+),(\\d+),(\\d+),(\\d+)");
    private static final Pattern UNIX_LINE =
            Pattern.compile("^([bcdlps-])\\S{9}\\S*\\s+\\S+\\s+\\S+\\s+\\S+\\s+(\\d+)\\s+\\S+\\s+\\S+\\s+\\S+ (.+)$");

    private final String host;
    private final Socket control = new Socket();
    private final InputStream in;
    private final OutputStream out;

    public FtpClient(String host, int port) throws IOException {
        this.host = host;
        try {
            control.connect(new InetSocketAddress(host, port), CONNECT_MS);
            control.setSoTimeout(READ_MS);
            in = new BufferedInputStream(control.getInputStream());
            out = control.getOutputStream();
            expect(reply(), 220);
            String r = send("USER anonymous");
            if (code(r) == 331) r = send("PASS anonymous");
            expect(r, 230);
            expect(send("TYPE I"), 200);
        } catch (IOException e) {
            control.close();
            throw e;
        }
    }

    public long size(String path) throws IOException {
        String r = send("SIZE " + path);
        expect(r, 213);
        try {
            return Long.parseLong(r.substring(4).trim());
        } catch (NumberFormatException e) {
            throw new IOException("Unlesbare Dateigröße: " + r);
        }
    }

    /** Reads from offset up to max bytes. */
    public byte[] read(String path, long offset, int max) throws IOException {
        ByteArrayOutputStream result = new ByteArrayOutputStream();
        boolean cut = false;
        try (Socket data = open()) {
            long skip = 0;
            if (offset > 0 && code(send("REST " + offset)) != 350) skip = offset;
            expect(send("RETR " + path), 125, 150);
            InputStream d = data.getInputStream();
            byte[] buf = new byte[16384];
            int n;
            while ((n = d.read(buf)) > 0) {
                int from = (int) Math.min(skip, n);
                skip -= from;
                int len = Math.min(n - from, max - result.size());
                result.write(buf, from, len);
                if (result.size() >= max) { cut = true; break; }
            }
        }
        String end = reply();
        if (!cut) expect(end, 226, 250);
        return result.toByteArray();
    }

    public void download(String path, OutputStream target, Progress progress) throws IOException {
        try (Socket data = open()) {
            expect(send("RETR " + path), 125, 150);
            copy(data.getInputStream(), target, progress);
        }
        expect(reply(), 226, 250);
    }

    public void upload(String path, InputStream source, Progress progress) throws IOException {
        try (Socket data = open()) {
            expect(send("STOR " + path), 125, 150);
            OutputStream d = data.getOutputStream();
            copy(source, d, progress);
            d.flush();
        }
        expect(reply(), 226, 250);
    }

    public List<Entry> list(String dir) throws IOException {
        expect(send("CWD " + dir), 250, 200);
        ByteArrayOutputStream text = new ByteArrayOutputStream();
        try (Socket data = open()) {
            expect(send("LIST"), 125, 150);
            copy(data.getInputStream(), text, null);
        }
        expect(reply(), 226, 250);
        return parseList(new String(text.toByteArray(), StandardCharsets.UTF_8));
    }

    static List<Entry> parseList(String text) {
        List<Entry> result = new ArrayList<>();
        for (String line : text.split("\r?\n")) {
            Matcher m = UNIX_LINE.matcher(line);
            if (!m.matches()) continue;
            String name = m.group(3);
            boolean link = m.group(1).equals("l");
            if (link && name.contains(" -> ")) name = name.substring(0, name.indexOf(" -> "));
            if (name.equals(".") || name.equals("..")) continue;
            result.add(new Entry(name, m.group(1).equals("d") || link, Long.parseLong(m.group(2))));
        }
        result.sort((a, b) -> a.dir != b.dir ? (a.dir ? -1 : 1) : a.name.compareToIgnoreCase(b.name));
        return result;
    }

    public boolean exists(String path) throws IOException {
        try {
            size(path);
            return true;
        } catch (FtpException e) {
            if (e.code == 550) return false;
            throw e;
        }
    }

    public void rename(String from, String to) throws IOException {
        expect(send("RNFR " + from), 350);
        expect(send("RNTO " + to), 250, 200);
    }

    public void delete(String path) throws IOException { expect(send("DELE " + path), 250, 200, 226); }

    /**
     * Uploads next to the target, checks the size and only then swaps. The file that was there
     * first is kept as ".bak" and never overwritten by later updates.
     */
    public void replace(String path, InputStream source, long size, Progress progress) throws IOException {
        String fresh = path + ".new", backup = path + ".bak", old = path + ".old";
        if (exists(fresh)) delete(fresh);
        upload(fresh, source, progress);
        long got = size(fresh);
        if (size >= 0 && got != size) {
            delete(fresh);
            throw new IOException("Übertragung unvollständig: " + got + " von " + size + " Bytes");
        }
        if (!exists(path)) { rename(fresh, path); return; }
        boolean first = !exists(backup);
        String aside = first ? backup : old;
        if (!first && exists(old)) delete(old);
        rename(path, aside);
        try {
            rename(fresh, path);
        } catch (IOException e) {
            rename(aside, path);
            throw e;
        }
        if (!first) delete(old);
    }

    /** Puts the ".bak" original back in place of the current file. */
    public void restore(String path) throws IOException {
        String backup = path + ".bak", old = path + ".old";
        if (!exists(backup)) throw new IOException("Keine Sicherung vorhanden");
        if (exists(old)) delete(old);
        boolean had = exists(path);
        if (had) rename(path, old);
        try {
            rename(backup, path);
        } catch (IOException e) {
            if (had) rename(old, path);
            throw e;
        }
        if (had) delete(old);
    }

    @Override public void close() {
        try { out.write("QUIT\r\n".getBytes(StandardCharsets.UTF_8)); } catch (IOException ignored) { }
        try { control.close(); } catch (IOException ignored) { }
    }

    /** Aborts a transfer from another thread. */
    public void abort() { try { control.close(); } catch (IOException ignored) { } }

    private Socket open() throws IOException {
        String r = send("PASV");
        expect(r, 227);
        Matcher m = PASV.matcher(r);
        if (!m.find()) throw new IOException("Unlesbare PASV-Antwort: " + r);
        int port = Integer.parseInt(m.group(5)) * 256 + Integer.parseInt(m.group(6));
        Socket s = new Socket();
        try {
            s.connect(new InetSocketAddress(host, port), CONNECT_MS);  // the server may report a wrong address
            s.setSoTimeout(READ_MS);
        } catch (IOException e) {
            s.close();
            throw e;
        }
        return s;
    }

    private static void copy(InputStream from, OutputStream to, Progress progress) throws IOException {
        byte[] buf = new byte[65536];
        long total = 0;
        int n;
        while ((n = from.read(buf)) > 0) {
            to.write(buf, 0, n);
            total += n;
            if (progress != null) progress.at(total);
        }
    }

    private String send(String command) throws IOException {
        if (command.indexOf('\r') >= 0 || command.indexOf('\n') >= 0) throw new IOException("Ungültiger Pfad");
        out.write((command + "\r\n").getBytes(StandardCharsets.UTF_8));
        out.flush();
        return reply();
    }

    private String reply() throws IOException {
        String line = line();
        if (line.length() > 3 && line.charAt(3) == '-') {
            String end = line.substring(0, 3) + " ";
            do line = line(); while (!line.startsWith(end));
        }
        return line;
    }

    private String line() throws IOException {
        ByteArrayOutputStream b = new ByteArrayOutputStream();
        int c;
        while ((c = in.read()) != '\n') {
            if (c < 0) throw new IOException("Die PS4 hat die Verbindung getrennt");
            if (c != '\r') b.write(c);
            if (b.size() > 8192) throw new IOException("Unerwartete Antwort vom Server");
        }
        return new String(b.toByteArray(), StandardCharsets.UTF_8);
    }

    private static int code(String r) {
        try { return Integer.parseInt(r.substring(0, 3)); } catch (RuntimeException e) { return 0; }
    }

    private static void expect(String r, int... ok) throws FtpException {
        int c = code(r);
        for (int o : ok) if (c == o) return;
        throw new FtpException(c, "FTP: " + r);
    }
}
