/*
 * Headless automation front end for the FreeJ2ME-Plus core: one command per stdin line,
 * one "@@ OK ..." / "@@ ERR ..." reply per command. Emulator logs go to stderr.
 * Links against FreeJ2ME-Plus, so this file is GPL-3.0-or-later.
 */
import java.awt.image.BufferedImage;
import java.io.*;
import java.util.concurrent.*;
import java.util.concurrent.atomic.AtomicLong;
import java.util.zip.CRC32;
import javax.imageio.ImageIO;
import javax.microedition.lcdui.Displayable;
import org.recompile.mobile.*;

public class J2MRunner {
    private static final AtomicLong frames = new AtomicLong();
    private static final AtomicLong uncaught = new AtomicLong();
    private static PrintStream proto;

    public static void main(String[] args) throws Exception {
        proto = new PrintStream(new FileOutputStream(FileDescriptor.out), true, "UTF-8");
        System.setOut(System.err);
        int width = Integer.parseInt(args[0]), height = Integer.parseInt(args[1]);
        String dataDir = args[2];
        Thread.setDefaultUncaughtExceptionHandler(new Thread.UncaughtExceptionHandler() {
            public void uncaughtException(Thread t, Throwable e) {
                uncaught.incrementAndGet();
                System.err.println("[UNCAUGHT] thread " + t.getName() + ": " + e);
                e.printStackTrace();
            }
        });
        Mobile.clearOldLog();
        Mobile.setPlatform(new MobilePlatform(width, height), new Runnable() {
            public void run() { applySettings(); }
        });
        Mobile.config.loadSystemSettings();
        Mobile.getPlatform().dataPath = dataDir + File.separator;
        Mobile.getPlatform().setPainter(new Runnable() {
            public void run() { frames.incrementAndGet(); }
        });
        reply(true, "ready");

        BufferedReader in = new BufferedReader(new InputStreamReader(System.in, "UTF-8"));
        String line;
        while ((line = in.readLine()) != null) {
            String[] p = line.split(" ", 2);
            try {
                if (p[0].equals("launch")) launch(p[1]);
                else if (p[0].equals("down")) { MobilePlatform.keyPressed(code(p[1])); reply(true, "down"); }
                else if (p[0].equals("up")) { MobilePlatform.keyReleased(code(p[1])); reply(true, "up"); }
                else if (p[0].equals("shot")) shot(p[1]);
                else if (p[0].equals("status")) status();
                else if (p[0].equals("quit")) { reply(true, "bye"); break; }
                else reply(false, "unknown command " + p[0]);
            } catch (Throwable e) {
                e.printStackTrace();
                reply(false, String.valueOf(e).replace('\n', ' '));
            }
        }
        System.exit(0);
    }

    private static void applySettings() {
        if (Mobile.config.settings.get("scrwidth") == null) return; // no application loaded yet
        Mobile.updateSettings();
        Mobile.getPlatform().resizeLCD(Mobile.lcdWidth, Mobile.lcdHeight);
    }

    private static void reply(boolean ok, String msg) {
        proto.println("@@ " + (ok ? "OK " : "ERR ") + msg);
    }

    private static void launch(String jar) throws Exception {
        if (!Mobile.getPlatform().load(new File(jar).getAbsoluteFile().toURI().toString())) {
            reply(false, "the emulator could not load the JAR");
            return;
        }
        // Like the desktop and libretro front ends: apply the per-application defaults
        // (colour mask off, key layout, frame limit) before the MIDlet starts.
        applySettings();
        Mobile.getPlatform().runJar();
        reply(true, "launched");
    }

    /* Logical key names -> the key code of the emulator's active phone layout. A number is sent raw. */
    private static int code(String name) throws Exception {
        if (name.startsWith("RAW:")) return Integer.parseInt(name.substring(4));
        String field = name.matches("[0-9]") ? "KEY_" + name
                : name.equals("OK") || name.equals("FIRE") ? "KEY_FIRE"
                : name.equals("SOFT_LEFT") ? "KEY_SOFT1"
                : name.equals("SOFT_RIGHT") || name.equals("BACK") ? "KEY_SOFT2"
                : name.equals("HASH") ? "KEY_POUND"
                : "KEY_" + name;
        return Mobile.getMobileKey(Mobile.class.getField(field).getInt(null));
    }

    private static void shot(String path) throws Exception {
        PlatformImage lcd = Mobile.getPlatform().getLcdFrontbuffer();
        int w = Mobile.getPlatform().lcdWidth, h = Mobile.getPlatform().lcdHeight;
        int[] px;
        synchronized (lcd) { px = lcd.getDataBuffer().clone(); }
        BufferedImage out = new BufferedImage(w, h, BufferedImage.TYPE_INT_RGB);
        out.setRGB(0, 0, w, h, px, 0, w);
        if (!ImageIO.write(out, "png", new File(path))) throw new IOException("no PNG writer");
        CRC32 crc = new CRC32();
        for (int v : px) { crc.update(v >>> 16); crc.update(v >>> 8); crc.update(v); }
        reply(true, w + "x" + h + " " + Long.toHexString(crc.getValue()) + " frames=" + frames.get());
    }

    /* responsive=false means the MIDP event thread did not run a probe within 3 s (a hang). */
    private static void status() throws Exception {
        boolean responsive = true;
        String screen = "none";
        if (Mobile.getDisplay() != null) {
            final CountDownLatch latch = new CountDownLatch(1);
            // callSerially, not postInputEvent: a pending setCurrent() clears the input queue.
            Mobile.getDisplay().callSerially(new Runnable() { public void run() { latch.countDown(); } });
            responsive = latch.await(3, TimeUnit.SECONDS);
            Displayable d = Mobile.getDisplay().getCurrent();
            if (d != null) screen = d.getClass().getName();
        }
        reply(true, "terminated=" + MobilePlatform.appTerminated + " responsive=" + responsive
                + " uncaught=" + uncaught.get() + " frames=" + frames.get() + " screen=" + screen);
    }
}
