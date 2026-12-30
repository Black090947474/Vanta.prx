package de.vantalog.core;

import static org.junit.Assert.*;

import java.io.IOException;
import java.nio.charset.StandardCharsets;
import java.util.*;
import javax.crypto.Cipher;
import javax.crypto.spec.*;
import org.junit.*;

public class KyasTest {
    static final String CODE = "00112233445566778899aabbccddeeff", T = KyasSync.TARGET, V = "/data/GoldHEN/plugins/VantaRL.sprx";
    CoreTest.Server server; FtpClient ftp;
    final Map<String, byte[]> net = new HashMap<>();
    final List<String> posts = new ArrayList<>(), said = new ArrayList<>(), installed = new ArrayList<>();
    final Map<String, String> mem = new HashMap<>();
    KyasSync sync; long now = 1000;

    @Before public void up() throws Exception { server = new CoreTest.Server(); ftp = new FtpClient("127.0.0.1", server.socket.getLocalPort()); fresh(); mem.put("on", "1"); mem.put("setup", "on"); mem.put("code", CODE); }
    @After public void down() throws Exception { ftp.close(); server.close(); }
    void fresh() {
        sync = new KyasSync(new KyasSync.Web() {
            public byte[] get(String u, int max) throws IOException { byte[] b = net.get(u.substring(u.lastIndexOf('/') + 1).replaceAll("\\?.*", "")); if (b == null) throw new IOException("404"); return b; }
            public String post(String u, byte[] b) { posts.add(new String(b, StandardCharsets.UTF_8)); return posts.size() + "\n"; }
        }, new KyasSync.Memory() {
            public String get(String k) { return mem.getOrDefault(k, ""); }
            public void put(String k, String v) { mem.put(k, v); }
        }, new KyasSync.Screen() { public void say(String s) { said.add(s); } public void installed(String v) { installed.add(v); } }, new java.io.File(System.getProperty("java.io.tmpdir")));
    }
    void step() throws Exception { sync.step(ftp, now += 61000); }
    static byte[] seal(byte[] plain, String code, String version) throws Exception {
        Cipher c = Cipher.getInstance("AES/GCM/NoPadding"); byte[] n = new byte[12]; new Random().nextBytes(n);
        c.init(Cipher.ENCRYPT_MODE, new SecretKeySpec(KyasSync.sha(("kyas update " + code).getBytes()), "AES"), new GCMParameterSpec(128, n)); c.updateAAD(version.getBytes());
        byte[] s = c.doFinal(plain), r = Arrays.copyOf(n, 12 + s.length); System.arraycopy(s, 0, r, 12, s.length); return r;
    }
    void publish(String text, String version, String code) throws Exception {
        int half = text.length() / 2;
        net.put("k-00.bin", seal(text.substring(0, half).getBytes(), code, version + "#0/2"));
        net.put("k-01.bin", seal(text.substring(half).getBytes(), code, version + "#1/2"));
        net.put("latest2.txt", ("version=" + version + "\nsha256=" + KyasSync.hex(KyasSync.sha(text.getBytes())) + "\nfile=k.bin\nparts=2\n").getBytes());
    }
    String at(String f) { byte[] x = server.files.get(f); return x == null ? null : new String(x, StandardCharsets.UTF_8); }

    @Test public void installsOnceAndSetsUp() throws Exception {
        server.files.put(KyasSync.INI, ("[default]\n" + V + "\n").getBytes());
        publish("eins", "4.1.0", CODE); step(); step();
        assertEquals("eins", at(T)); assertEquals(List.of("4.1.0"), installed);
        assertEquals("[default]\n" + T + "\n;#kyas " + V + "\n", at(KyasSync.INI)); assertEquals("[default]\n" + V + "\n", at(KyasSync.INI + ".bak"));
        publish("zwei", "4.2.0", CODE); fresh(); step();
        assertEquals("zwei", at(T)); assertEquals(List.of("4.1.0", "4.2.0"), installed);
        mem.put("on", ""); mem.put("setup", "off"); step();
        assertEquals("[default]\n" + V + "\n", at(KyasSync.INI));
    }
    @Test public void changesByHandStay() throws Exception {
        publish("eins", "1", CODE); step(); server.files.put(KyasSync.INI, ("[default]\n" + V + "\n").getBytes());
        publish("zwei", "2", CODE); step(); assertEquals("[default]\n" + V + "\n", at(KyasSync.INI)); assertEquals("zwei", at(T));
    }
    @Test public void refusesForeignFiles() throws Exception {
        server.files.put(T, "alt".getBytes());
        publish("boese", "9", "ffffffffffffffffffffffffffffffff"); step(); assertEquals("alt", at(T));
        publish("neu", "9", CODE); net.put("latest2.txt", new String(net.get("latest2.txt")).replace("version=9", "version=8").getBytes()); step(); assertEquals("alt", at(T));
        net.put("latest2.txt", "version=1\nsha256=00\nfile=../x\nparts=1\n".getBytes()); step(); assertEquals("alt", at(T));
        net.clear(); step(); assertEquals("alt", at(T)); assertTrue(installed.isEmpty());
    }
    @Test public void partsInTheWrongOrderAreRefused() throws Exception {
        server.files.put(T, "alt".getBytes());
        publish("neu!", "9", CODE); byte[] a = net.get("k-00.bin"); net.put("k-00.bin", net.get("k-01.bin")); net.put("k-01.bin", a);
        step(); assertEquals("alt", at(T));
        publish("neu!", "9", CODE); net.remove("k-01.bin"); step(); assertEquals("alt", at(T));
        publish("neu!", "9", CODE); step(); assertEquals("neu!", at(T)); assertEquals("alt", at(T + ".bak"));
    }
    @Test public void sendsChangedStatusOnly() throws Exception {
        step(); assertTrue(posts.get(0).startsWith("Kyas Hub v? no status")); step(); assertEquals(1, posts.size());
        server.files.put(KyasSync.STATUS, "Kyas Hub v4\nup=1".getBytes()); step(); step(); assertEquals(2, posts.size()); assertTrue(posts.get(1).contains("plugins.ini ----\nmissing\n---- app 1.4"));
    }
    @Test public void offMeansOff() throws Exception { mem.clear(); publish("eins", "1", CODE); step(); assertNull(at(T)); assertTrue(posts.isEmpty()); }
    @Test public void twoCopiesBecomeOne() throws Exception { // the file as it was on the console
        String a = "[settings]\r\nshow_load_notification=true\r\n\r\n[default]\r\n" + T + "\r\ncomment=GoldHEN Plugins\r\n\r\n[CUSA07669]\r\n/data/GoldHEN/plugins/weedware.prx\r\n\r\n[CUSA01433]\r\n/data/GoldHEN/plugins/kyasHub.sprx\r\n";
        String b = a.replace("/data/GoldHEN/plugins/kyasHub", ";#kyas /data/GoldHEN/plugins/kyasHub");
        mem.put("setup", ""); server.files.put(KyasSync.INI, a.getBytes()); step(); assertEquals(b, at(KyasSync.INI)); step(); assertEquals(b, at(KyasSync.INI));
        assertEquals(b, PluginsIni.single(b, T)); assertEquals("[default]\n" + T + "\n;#kyas " + T + "\n", PluginsIni.single("[default]\n" + T + "\n" + T + "\n", T));
        assertEquals("[x]\n" + V + "\n", PluginsIni.single("[x]\n" + V + "\n", T)); String only = "[x]\n/a/kyasHub.sprx\n"; assertEquals(only, PluginsIni.single(only, T));
    }
    @Test public void iniSections() {
        assertEquals("[default]\n" + T + "\n", PluginsIni.on("", T));
        String a = "; notes\r\n[default]\r\n/x/a.prx\r\n[CUSA01433]\r\n" + V + "\r\n/x/kyas_hub_test.sprx\r\n";
        String on = PluginsIni.on(a, T);
        assertEquals("; notes\r\n[default]\r\n/x/a.prx\r\n[CUSA01433]\r\n" + T + "\r\n;#kyas " + V + "\r\n;#kyas /x/kyas_hub_test.sprx\r\n", on);
        assertEquals(on, PluginsIni.on(on, T)); assertEquals(a, PluginsIni.off(on, T));
        assertEquals("[default]\n" + T + "\n;" + V + "\n", PluginsIni.on("[default]\n;" + V + "\n", T));
    }
}
