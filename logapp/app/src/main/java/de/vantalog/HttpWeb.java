package de.vantalog;

import de.vantalog.core.KyasSync;
import java.io.ByteArrayOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.net.HttpURLConnection;
import java.net.URL;
import java.nio.charset.StandardCharsets;

final class HttpWeb implements KyasSync.Web {
    @Override public byte[] get(String url, int max) throws IOException {
        HttpURLConnection c = open(url);
        try {
            if (c.getResponseCode() != 200) throw new IOException("Server antwortet mit " + c.getResponseCode());
            return read(c.getInputStream(), max);
        } finally { c.disconnect(); }
    }

    @Override public String post(String url, byte[] body) throws IOException {
        HttpURLConnection c = open(url);
        try {
            c.setRequestMethod("POST");
            c.setDoOutput(true);
            c.setRequestProperty("Content-Type", "text/plain; charset=utf-8");
            c.setFixedLengthStreamingMode(body.length);
            try (OutputStream o = c.getOutputStream()) { o.write(body); }
            if (c.getResponseCode() != 200) throw new IOException("Server antwortet mit " + c.getResponseCode());
            return new String(read(c.getInputStream(), 200), StandardCharsets.UTF_8);
        } finally { c.disconnect(); }
    }

    private static HttpURLConnection open(String url) throws IOException {
        HttpURLConnection c = (HttpURLConnection) new URL(url).openConnection();
        c.setConnectTimeout(10000);
        c.setReadTimeout(20000);
        c.setUseCaches(false);
        return c;
    }

    private static byte[] read(InputStream in, int max) throws IOException {
        ByteArrayOutputStream b = new ByteArrayOutputStream();
        byte[] buf = new byte[16384];
        try (in) {
            for (int n; (n = in.read(buf)) > 0; ) {
                b.write(buf, 0, n);
                if (b.size() > max) throw new IOException("Antwort zu groß");
            }
        }
        return b.toByteArray();
    }
}
