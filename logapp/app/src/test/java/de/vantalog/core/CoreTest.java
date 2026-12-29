package de.vantalog.core;

import static org.junit.Assert.*;

import java.io.*;
import java.net.*;
import java.nio.charset.StandardCharsets;
import java.util.*;
import java.util.concurrent.ConcurrentHashMap;
import org.junit.*;

public class CoreTest {
    /** Minimal FTP server that keeps files in memory. */
    static final class Server implements Closeable {
        final ServerSocket socket = new ServerSocket(0, 5, InetAddress.getLoopbackAddress());
        final Map<String, byte[]> files = new ConcurrentHashMap<>();
        volatile boolean rest = true, cutUpload = false, failSwap = false;
        Server() throws IOException { Thread t = new Thread(() -> { while (!socket.isClosed()) try { Socket s = socket.accept(); new Thread(() -> serve(s)).start(); } catch (IOException e) { return; } }); t.setDaemon(true); t.start(); }
        void serve(Socket s) {
            try (s) {
                BufferedReader in = new BufferedReader(new InputStreamReader(s.getInputStream(), StandardCharsets.UTF_8)); OutputStream o = s.getOutputStream();
                ServerSocket pasv = null; long at = 0; String from = null; say(o, "220 hi"); String l;
                while ((l = in.readLine()) != null) {
                    String c = l.split(" ")[0], a = l.length() > c.length() ? l.substring(c.length() + 1) : "";
                    switch (c) {
                        case "USER": say(o, "331 pw"); break;
                        case "PASS": say(o, "230-welcome\r\n230 ok"); break;
                        case "TYPE": case "CWD": say(o, "250 ok".replace("250", c.equals("TYPE") ? "200" : "250")); break;
                        case "SIZE": say(o, files.containsKey(a) ? "213 " + files.get(a).length : "550 no file"); break;
                        case "PASV": pasv = new ServerSocket(0, 1, InetAddress.getLoopbackAddress()); int p = pasv.getLocalPort(); say(o, "227 Entering (10,9,9,9," + p / 256 + "," + p % 256 + ")"); break;
                        case "REST": if (rest) { at = Long.parseLong(a); say(o, "350 ok"); } else say(o, "502 no"); break;
                        case "RETR": { say(o, "150 go"); try (Socket d = pasv.accept()) { byte[] f = files.get(a); d.getOutputStream().write(f, (int) at, f.length - (int) at); } at = 0; say(o, "226 done"); break; }
                        case "STOR": { say(o, "150 go"); byte[] f; try (Socket d = pasv.accept()) { f = d.getInputStream().readAllBytes(); } files.put(a, cutUpload ? Arrays.copyOf(f, f.length / 2) : f); say(o, "226 done"); break; }
                        case "LIST": say(o, "150 go"); try (Socket d = pasv.accept()) { d.getOutputStream().write("drwxr-xr-x 1 ps4 ps4 0 Jan 1 00:00 plugins\r\n-rw-r--r-- 1 ps4 ps4 42 Jan 1 00:00 my file.txt\r\n".getBytes()); } say(o, "226 done"); break;
                        case "RNFR": from = a; say(o, "350 ok"); break;
                        case "RNTO": if (failSwap && from.endsWith(".new")) { say(o, "550 no"); break; } files.put(a, files.remove(from)); say(o, "250 ok"); break;
                        case "DELE": files.remove(a); say(o, "250 ok"); break;
                        case "QUIT": return;
                        default: say(o, "502 ?");
                    }
                }
            } catch (IOException ignored) { }
        }
        static void say(OutputStream o, String t) throws IOException { o.write((t + "\r\n").getBytes()); o.flush(); }
        public void close() throws IOException { socket.close(); }
    }
    static final String LOG = "/data/GoldHEN/vanta.log", P = "/data/GoldHEN/plugins/VantaRL.sprx";
    Server server; FtpClient ftp;
    @Before public void up() throws Exception { server = new Server(); ftp = new FtpClient("127.0.0.1", server.socket.getLocalPort()); }
    @After public void down() throws Exception { ftp.close(); server.close(); }
    static byte[] b(String s) { return s.getBytes(StandardCharsets.UTF_8); }
    static InputStream in(String s) { return new ByteArrayInputStream(b(s)); }
    String at(String f) { byte[] x = server.files.get(f); return x == null ? null : new String(x, StandardCharsets.UTF_8); }

    void follow() throws Exception {
        LogTail t = new LogTail(LOG);
        server.files.put(LOG, b("eins\nzwei\ndr"));
        assertEquals(List.of("eins", "zwei"), t.poll(ftp));
        assertEquals(List.of(), t.poll(ftp));
        server.files.put(LOG, b("eins\nzwei\ndrei ü\nv"));
        assertEquals(List.of("drei ü"), t.poll(ftp));
        server.files.put(LOG, b("neu\n"));
        assertEquals(List.of("--- neues Log ---", "neu"), t.poll(ftp));
    }
    @Test public void followsLog() throws Exception { follow(); }
    @Test public void followsLogWithoutRest() throws Exception { server.rest = false; follow(); }
    @Test public void bigLogStartsNearTheEnd() throws Exception {
        StringBuilder s = new StringBuilder(); for (int i = 0; i < 100000; i++) s.append("zeile ").append(i).append('\n');
        server.files.put(LOG, b(s.toString())); List<String> l = new LogTail(LOG).poll(ftp);
        assertEquals("zeile 99999", l.get(l.size() - 1)); assertTrue(l.get(0).matches("zeile \\d+")); assertTrue(l.size() < 60000);
    }
    @Test public void missingFileIs550() throws Exception { try { new LogTail(LOG).poll(ftp); fail(); } catch (FtpClient.FtpException e) { assertEquals(550, e.code); } }
    @Test public void listsFolders() throws Exception { List<FtpClient.Entry> l = ftp.list("/data"); assertEquals(2, l.size()); assertTrue(l.get(0).dir); assertEquals("my file.txt", l.get(1).name); assertEquals(42, l.get(1).size); }
    @Test public void keepsTheFirstOriginal() throws Exception {
        server.files.put(P, b("original")); ftp.replace(P, in("v4a"), 3, null); ftp.replace(P, in("v4bb"), 4, null);
        assertEquals("v4bb", at(P)); assertEquals("original", at(P + ".bak")); assertEquals(2, server.files.size());
    }
    @Test public void cutUploadChangesNothing() throws Exception {
        server.files.put(P, b("original")); server.cutUpload = true;
        try { ftp.replace(P, in("kaputt"), 6, null); fail(); } catch (IOException e) { }
        assertEquals("original", at(P)); assertEquals(1, server.files.size());
    }
    @Test public void failedSwapRollsBack() throws Exception {
        server.files.put(P, b("original")); server.failSwap = true;
        try { ftp.replace(P, in("neu"), 3, null); fail(); } catch (IOException e) { }
        assertEquals("original", at(P));
    }
    @Test public void restoresOriginal() throws Exception {
        server.files.put(P, b("original")); ftp.replace(P, in("v4"), 2, null); ftp.restore(P);
        assertEquals("original", at(P)); assertEquals(1, server.files.size());
    }
    @Test public void noLineBreaksInPaths() throws Exception { try { ftp.size("/a\r\nDELE /b"); fail(); } catch (IOException e) { } }
    @Test public void removesSecrets() {
        String s = Redactor.clean("[lic] Discord /link gate active | hwid=ab12cd34 | srv=https://x.y/z");
        assertFalse(s.contains("ab12cd34")); assertFalse(s.contains("x.y")); assertTrue(s.contains("gate active"));
        assertFalse(Redactor.clean("{\"hwid\":\"QQ11\",\"code\":\"X7K2P9\"}").matches(".*(QQ11|X7K2P9).*"));
        assertFalse(Redactor.clean("got ABCD-1234-EFGH ok").contains("1234"));
        assertFalse(Redactor.clean("a@b.de 192.168.0.5").matches(".*(@|192).*"));
        assertFalse(Redactor.clean("vh_token=aa11 install_id: bb22").matches(".*(aa11|bb22).*"));
        String t = "[ue3] LIVE CAR: BoostC=0x4A8 PRI=0x410 | gnd=0x7C/0x1 pos=(-120,3300,17)"; assertEquals(t, Redactor.clean(t));
        String f = "[bot] FIRST ACTION! model=SKYBOT-V4 infer=812us thr=1.00"; assertEquals(f, Redactor.clean(f));
    }
}
