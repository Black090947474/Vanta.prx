package de.vantalog.core;

import java.util.ArrayList;
import java.util.LinkedHashSet;
import java.util.List;
import java.util.Locale;
import java.util.Set;

/** Edits GoldHEN's plugins.ini: one bot on, the others off, and back again. */
public final class PluginsIni {
    private static final String OFF = ";#kyas ";

    private PluginsIni() { }

    private static String name(String line, String target) {
        String s = line.trim().toLowerCase(Locale.ROOT);
        if (s.isEmpty() || s.startsWith(";") || s.startsWith("#") || s.startsWith("[") || s.equals(target.toLowerCase(Locale.ROOT))) return "";
        return s.substring(s.lastIndexOf('/') + 1).replaceAll("[^a-z0-9]", "");
    }

    private static boolean kyasCopy(String line, String target) { return name(line, target).startsWith("kyashub"); }

    private static boolean otherBot(String line, String target) {
        String n = name(line, target);
        return n.contains("vantarl") || n.contains("skybot") || n.startsWith("kyashub");
    }

    /** Kyas Hub under two names, or twice in the list, stops the game while it starts: only one stays on. */
    public static String single(String text, String target) {
        List<String> lines = split(text);
        boolean there = false, changed = false;
        for (String l : lines) there |= l.trim().equalsIgnoreCase(target);
        if (!there) return text;
        there = false;
        for (int i = 0; i < lines.size(); i++) {
            boolean own = lines.get(i).trim().equalsIgnoreCase(target);
            if (kyasCopy(lines.get(i), target) || (own && there)) {
                lines.set(i, OFF + lines.get(i));
                changed = true;
            }
            there |= own;
        }
        String end = text.contains("\r\n") ? "\r\n" : "\n";
        return changed ? String.join(end, lines) + end : text;
    }

    /** Switches other bots off and the target on, in the same section. Everything else stays as it is. */
    public static String on(String text, String target) {
        String end = text.contains("\r\n") ? "\r\n" : "\n";
        List<String> lines = split(text);
        Set<String> places = new LinkedHashSet<>();
        String section = "";
        boolean there = false;
        for (int i = 0; i < lines.size(); i++) {
            String s = lines.get(i).trim();
            if (s.startsWith("[")) section = s.toLowerCase(Locale.ROOT);
            there |= s.equalsIgnoreCase(target);
            if (!otherBot(s, target)) continue;
            lines.set(i, OFF + lines.get(i));
            places.add(section);
        }
        if (!there) {
            if (places.isEmpty() || places.contains("[default]") || places.contains("")) {
                places.clear();
                places.add("[default]");
            }
            for (String p : places) add(lines, p, target);
        }
        return String.join(end, lines) + end;
    }

    /** Takes the target out and switches on exactly what {@link #on} switched off. */
    public static String off(String text, String target) {
        String end = text.contains("\r\n") ? "\r\n" : "\n";
        List<String> result = new ArrayList<>();
        for (String l : split(text)) {
            if (l.trim().equalsIgnoreCase(target)) continue;
            result.add(l.startsWith(OFF) ? l.substring(OFF.length()) : l);
        }
        return String.join(end, result) + end;
    }

    private static void add(List<String> lines, String section, String target) {
        for (int i = 0; i < lines.size(); i++)
            if (lines.get(i).trim().equalsIgnoreCase(section)) { lines.add(i + 1, target); return; }
        lines.add(section);
        lines.add(target);
    }

    private static List<String> split(String text) {
        List<String> l = new ArrayList<>(List.of(text.split("\r?\n", -1)));
        while (!l.isEmpty() && l.get(l.size() - 1).isEmpty()) l.remove(l.size() - 1);
        return l;
    }
}
