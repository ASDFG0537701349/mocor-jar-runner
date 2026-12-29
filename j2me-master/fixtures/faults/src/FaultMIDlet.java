import javax.microedition.lcdui.Canvas;
import javax.microedition.lcdui.Display;
import javax.microedition.lcdui.Graphics;
import javax.microedition.midlet.MIDlet;

/** Deliberately broken: key 1 throws, key 2 blocks the event thread. Used to test fault detection. */
public class FaultMIDlet extends MIDlet {
    protected void startApp() {
        Display.getDisplay(this).setCurrent(new Canvas() {
            protected void paint(Graphics g) {
                g.setColor(0x008000);
                g.fillRect(0, 0, getWidth(), getHeight());
                g.setColor(0xFFFFFF);
                g.drawString("faults", 4, 4, Graphics.LEFT | Graphics.TOP);
            }

            protected void keyPressed(int key) {
                if (key == KEY_NUM1) {
                    int[] none = new int[0];
                    none[1] = 1;
                }
                while (key == KEY_NUM2) {
                    Thread.yield();
                }
            }
        });
    }

    protected void pauseApp() {}

    protected void destroyApp(boolean unconditional) {}
}
