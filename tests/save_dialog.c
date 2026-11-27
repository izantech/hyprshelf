#include <gtk/gtk.h>

static gboolean dialog_focused(GtkWidget *dialog, GdkEventFocus *event, gpointer data) {
    g_print("Save dialog focused\n");
    return FALSE;
}

static gboolean dialog_key(GtkWidget *dialog, GdkEventKey *event, gpointer data) {
    if (event->keyval != GDK_KEY_Escape)
        return FALSE;
    gtk_dialog_response(GTK_DIALOG(dialog), GTK_RESPONSE_CANCEL);
    return TRUE;
}

static gboolean confirm_close(GtkWidget *window, GdkEvent *event, gpointer data) {
    GtkWidget *dialog = gtk_message_dialog_new(GTK_WINDOW(window), GTK_DIALOG_MODAL,
        GTK_MESSAGE_QUESTION, GTK_BUTTONS_OK_CANCEL, "Save changes before closing?");
    gtk_window_set_title(GTK_WINDOW(dialog), "Save changes");
    g_signal_connect(dialog, "focus-in-event", G_CALLBACK(dialog_focused), NULL);
    g_signal_connect(dialog, "key-press-event", G_CALLBACK(dialog_key), NULL);
    int response = gtk_dialog_run(GTK_DIALOG(dialog));
    gtk_widget_destroy(dialog);
    return response != GTK_RESPONSE_OK;
}

int main(int argc, char **argv) {
    gtk_init(&argc, &argv);
    GtkWidget *window = gtk_window_new(GTK_WINDOW_TOPLEVEL);
    gtk_window_set_title(GTK_WINDOW(window), "Unsaved document");
    gtk_window_set_default_size(GTK_WINDOW(window), 360, 240);
    gtk_container_add(GTK_CONTAINER(window), gtk_label_new("Unsaved changes"));
    g_signal_connect(window, "delete-event", G_CALLBACK(confirm_close), NULL);
    g_signal_connect(window, "destroy", G_CALLBACK(gtk_main_quit), NULL);
    gtk_widget_show_all(window);
    gtk_main();
    return 0;
}
