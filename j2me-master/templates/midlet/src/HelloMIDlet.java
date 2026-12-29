import javax.microedition.lcdui.Canvas;
import javax.microedition.lcdui.Display;
import javax.microedition.lcdui.Graphics;
import javax.microedition.midlet.MIDlet;

public class HelloMIDlet extends MIDlet {
    protected void startApp() {
        Display.getDisplay(this).setCurrent(new Canvas() {
            private int presses;

            protected void paint(Graphics g) {
                g.setColor(0xFFFFFF);
                g.fillRect(0, 0, getWidth(), getHeight());
                g.setColor(0);
                g.drawString("Hello: " + presses, getWidth() / 2, getHeight() / 2, Graphics.HCENTER | Graphics.TOP);
            }

            protected void keyPressed(int key) {
                presses++;
                repaint();
            }
        });
    }

    protected void pauseApp() {}

    protected void destroyApp(boolean unconditional) {}
}
