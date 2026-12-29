import java.io.IOException;
import javax.microedition.lcdui.Canvas;
import javax.microedition.lcdui.Graphics;
import javax.microedition.lcdui.Image;

public class BoardCanvas extends Canvas {
    private final boolean textMode;
    private Image icon;
    private int x = 2, y = 2;
    private String last = "-";

    public BoardCanvas(boolean textMode) {
        this.textMode = textMode;
        try {
            icon = Image.createImage("/icon.png");
        } catch (IOException e) {
            icon = null;
        }
    }

    protected void paint(Graphics g) {
        int w = getWidth();
        g.setColor(0x102040);
        g.fillRect(0, 0, w, getHeight());
        g.setColor(0xFFFFFF);
        if (textMode) {
            String[] lines = {"English 123, ok!", "\u05e9\u05dc\u05d5\u05dd \u05e2\u05d5\u05dc\u05dd",
                "\u05de\u05e1\u05e4\u05e8 42 (ABC)?"};
            for (int i = 0; i < lines.length; i++) {
                g.drawString(lines[i], 4, 4 + i * 20, Graphics.LEFT | Graphics.TOP);
            }
        } else {
            g.drawString("Key: " + last, 4, 4, Graphics.LEFT | Graphics.TOP);
            if (icon != null) {
                g.drawImage(icon, x * 16, y * 16, Graphics.LEFT | Graphics.TOP);
            }
        }
    }

    protected void keyPressed(int key) {
        last = String.valueOf(key);
        int action = getGameAction(key);
        if (action == LEFT) {
            x--;
        } else if (action == RIGHT) {
            x++;
        } else if (action == UP) {
            y--;
        } else if (action == DOWN) {
            y++;
        }
        repaint();
    }
}
