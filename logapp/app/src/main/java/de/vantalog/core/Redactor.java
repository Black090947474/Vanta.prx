package de.vantalog.core;

import java.util.regex.Pattern;

/** Removes keys, codes and ids before a line is shown or saved. */
public final class Redactor {
    private static final String HIDDEN = "[entfernt]";
    private static final Pattern NAMED = Pattern.compile(
            "(?i)(\\b(?:vh_token|install_id|hwid|license|licence|lic_?key|key|token|code|nonce|secret|password|passwort|psid|srv)\\b\"?\\s*[:=]\\s*\"?)([^\\s\"|,}]+)");
    private static final Pattern GROUPS = Pattern.compile("\\b[A-Z0-9]{4,8}(?:-[A-Z0-9]{4,8}){1,7}\\b");
    private static final Pattern LONG_HEX = Pattern.compile("\\b(?!0[xX])[0-9a-fA-F]{24,}\\b");
    private static final Pattern MAIL = Pattern.compile("[\\w.+-]+@[\\w-]+\\.[\\w.-]+");
    private static final Pattern IP = Pattern.compile("\\b\\d{1,3}(?:\\.\\d{1,3}){3}\\b");

    private Redactor() { }

    public static String clean(String line) {
        String s = NAMED.matcher(line).replaceAll("$1" + HIDDEN);
        s = GROUPS.matcher(s).replaceAll(HIDDEN);
        s = LONG_HEX.matcher(s).replaceAll(HIDDEN);
        s = MAIL.matcher(s).replaceAll(HIDDEN);
        return IP.matcher(s).replaceAll(HIDDEN);
    }
}
