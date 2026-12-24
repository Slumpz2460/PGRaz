package dev.pgrazor;

import android.app.Activity;
import android.app.AlertDialog;
import android.content.*;
import android.net.Uri;
import android.os.Build;
import android.os.Environment;
import android.provider.DocumentsContract;
import android.provider.MediaStore;
import android.widget.Button;
import android.widget.LinearLayout;
import android.widget.Toast;
import java.io.*;

/** Keep picker grants separate from the app's own pending Downloads entries. */
final class DocumentExport {
    private DocumentExport() {}
    private static final String FOLDER = Environment.DIRECTORY_DOWNLOADS + "/PGRazor/";

    // Some Android builds fail to grant access via the Downloads shortcut. Prefer the
    // same folder through internal storage. The user can still choose any provider.
    static void startInDownloads(Intent intent) {
        if (Build.VERSION.SDK_INT >= 26) intent.putExtra(DocumentsContract.EXTRA_INITIAL_URI,
            DocumentsContract.buildDocumentUri("com.android.externalstorage.documents",
                "primary:" + Environment.DIRECTORY_DOWNLOADS));
    }

    static void choose(Activity activity, int request, String name, String mime, Runnable downloads) {
        Runnable picker = () -> {
            Intent intent = new Intent(Intent.ACTION_CREATE_DOCUMENT).addCategory(Intent.CATEGORY_OPENABLE)
                .setType(mime).putExtra(Intent.EXTRA_TITLE, name);
            startInDownloads(intent);
            try { activity.startActivityForResult(intent, request); }
            catch (ActivityNotFoundException | SecurityException e) { Toast.makeText(activity,I18n.t("file_picker_unavailable"),Toast.LENGTH_LONG).show(); }
        };
        if (Build.VERSION.SDK_INT < 29) { picker.run(); return; }
        Context ui = Theme.wrap(activity);
        LinearLayout actions = new LinearLayout(ui);
        actions.setOrientation(LinearLayout.VERTICAL);
        Button direct = destination(actions, I18n.t("export_save_to_downloads"));
        Button browse = destination(actions, I18n.t("export_choose_location"));
        AlertDialog dialog = new AlertDialog.Builder(ui).setTitle(I18n.format("export_save_title", name))
            .setView(actions).setNegativeButton(I18n.t("cancel"), null).create();
        direct.setOnClickListener(v -> { dialog.dismiss(); downloads.run(); });
        browse.setOnClickListener(v -> { dialog.dismiss(); picker.run(); });
        dialog.setOnShowListener(d -> {
            Theme.apply(dialog, actions);
            Theme.selected(direct, true);
        });
        dialog.show();
    }

    private static Button destination(LinearLayout actions, String label) {
        Button button = new Button(actions.getContext());
        button.setText(label);
        button.setMinHeight(Theme.dp(actions.getContext(), 52));
        button.setSingleLine(false);
        actions.addView(button);
        return button;
    }

    static VerifiedExport.Destination picked(Context context, Uri uri) throws IOException {
        if (uri == null || !"content".equals(uri.getScheme())) throw new IOException(I18n.t("export_select_document"));
        return document(context.getContentResolver(), uri, false);
    }

    static VerifiedExport.Destination downloads(Context context, String name, String mime) throws IOException {
        if (Build.VERSION.SDK_INT < 29) throw new IOException(I18n.t("export_picker_required"));
        ContentResolver resolver = context.getContentResolver();
        ContentValues values = new ContentValues();
        values.put(MediaStore.MediaColumns.DISPLAY_NAME, name);
        values.put(MediaStore.MediaColumns.MIME_TYPE, mime);
        values.put(MediaStore.MediaColumns.RELATIVE_PATH, FOLDER);
        values.put(MediaStore.MediaColumns.IS_PENDING, 1);
        try {
            Uri uri = resolver.insert(MediaStore.Downloads.EXTERNAL_CONTENT_URI, values);
            if (uri == null) throw new IOException(I18n.t("export_create_failed"));
            return document(resolver, uri, true);
        } catch (RuntimeException error) { throw new IOException(I18n.t("export_downloads_unavailable"), error); }
    }

    private static VerifiedExport.Destination document(ContentResolver resolver, Uri uri, boolean pending) {
        return new VerifiedExport.Destination() {
            public OutputStream openWrite() throws IOException { return resolver.openOutputStream(uri, "wt"); }
            public InputStream openRead() throws IOException { return resolver.openInputStream(uri); }
            public void publish() throws IOException {
                if (!pending) return;
                ContentValues values = new ContentValues();
                values.put(MediaStore.MediaColumns.IS_PENDING, 0);
                if (resolver.update(uri, values, null, null) != 1) throw new IOException(I18n.t("export_publish_failed"));
            }
            public boolean discard() throws IOException {
                return pending ? resolver.delete(uri, null, null) == 1 : DocumentsContract.deleteDocument(resolver, uri);
            }
        };
    }

    static String failure(IOException error, boolean picked) {
        String hint = picked && Build.VERSION.SDK_INT >= 29 ? I18n.t("export_hint_downloads") : "";
        return I18n.format("export_save_failed", error.getMessage(), hint);
    }
}
