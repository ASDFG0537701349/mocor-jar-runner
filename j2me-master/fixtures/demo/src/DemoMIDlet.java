import javax.microedition.lcdui.Command;
import javax.microedition.lcdui.CommandListener;
import javax.microedition.lcdui.Display;
import javax.microedition.lcdui.Displayable;
import javax.microedition.lcdui.Form;
import javax.microedition.lcdui.List;
import javax.microedition.midlet.MIDlet;
import javax.microedition.rms.RecordStore;
import javax.microedition.rms.RecordStoreException;

/** Test application: LCDUI menu, a game canvas with an image, text in two scripts, an RMS counter. */
public class DemoMIDlet extends MIDlet implements CommandListener {
    private List menu;
    private final Command back = new Command("Back", Command.BACK, 1);

    protected void startApp() {
        menu = new List("Demo menu", List.IMPLICIT);
        menu.append("Canvas", null);
        menu.append("Text", null);
        menu.append("Counter", null);
        menu.append("Exit", null);
        menu.setCommandListener(this);
        show(menu);
    }

    protected void pauseApp() {}

    protected void destroyApp(boolean unconditional) {}

    private void show(Displayable d) {
        Display.getDisplay(this).setCurrent(d);
    }

    public void commandAction(Command c, Displayable d) {
        if (c == back) {
            show(menu);
            return;
        }
        if (d != menu) {
            return;
        }
        switch (menu.getSelectedIndex()) {
            case 0:
                open(new BoardCanvas(false));
                break;
            case 1:
                open(new BoardCanvas(true));
                break;
            case 2:
                Form form = new Form("Counter");
                form.append("Launches of this screen: " + bumpCounter());
                open(form);
                break;
            default:
                notifyDestroyed();
        }
    }

    private void open(Displayable d) {
        d.addCommand(back);
        d.setCommandListener(this);
        show(d);
    }

    private int bumpCounter() {
        try {
            RecordStore store = RecordStore.openRecordStore("counter", true);
            int value = 1;
            if (store.getNumRecords() == 0) {
                store.addRecord(new byte[] {1}, 0, 1);
            } else {
                value = store.getRecord(1)[0] + 1;
                store.setRecord(1, new byte[] {(byte) value}, 0, 1);
            }
            store.closeRecordStore();
            return value;
        } catch (RecordStoreException e) {
            return -1;
        }
    }
}
