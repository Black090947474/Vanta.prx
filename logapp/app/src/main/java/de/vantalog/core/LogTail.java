package de.vantalog.core;

import java.io.ByteArrayOutputStream;
import java.io.IOException;
import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import java.util.List;

/** Follows a growing file and returns complete, cleaned lines. */
public final class LogTail {
    private static final int CHUNK = 256 * 1024, FIRST = 512 * 1024, MAX_LINE = 8192;

    private final String path;
    private final ByteArrayOutputStream partial = new ByteArrayOutputStream();
    private long offset = -1;
    private boolean skipFirst;

    public LogTail(String path) { this.path = path; }

    public List<String> poll(FtpClient ftp) throws IOException {
        List<String> lines = new ArrayList<>();
        long size = ftp.size(path);
        if (offset < 0) {
            offset = Math.max(0, size - FIRST);
            skipFirst = offset > 0;
        } else if (size < offset) {  // the plugin started a new log
            offset = 0;
            partial.reset();
            skipFirst = false;
            lines.add("--- neues Log ---");
        }
        while (offset < size) {
            byte[] data = ftp.read(path, offset, (int) Math.min(CHUNK, size - offset));
            if (data.length == 0) break;
            offset += data.length;
            split(data, lines);
        }
        return lines;
    }

    private void split(byte[] data, List<String> lines) {
        for (byte b : data) {
            if (b != '\n') {
                if (partial.size() < MAX_LINE) partial.write(b);
                continue;
            }
            String line = new String(partial.toByteArray(), StandardCharsets.UTF_8).replace("\r", "");
            partial.reset();
            if (skipFirst) skipFirst = false;
            else lines.add(Redactor.clean(line));
        }
    }
}
