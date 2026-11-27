package com.iisacc.iigui;

import android.app.Activity;
import android.app.Fragment;
import android.content.ClipData;
import android.content.ContentResolver;
import android.content.Intent;
import android.net.Uri;
import android.os.Bundle;
import android.os.Handler;
import android.os.Build;
import android.provider.DocumentsContract;

import java.io.File;
import java.io.FileOutputStream;
import java.io.InputStream;
import java.util.ArrayList;
import java.util.concurrent.atomic.AtomicLong;

/** Storage Access Framework endpoint. Each Fragment owns exactly one native request. */
public final class AndroidDocumentPickerBridge {
    private AndroidDocumentPickerBridge() {}
    private static native void nativeComplete(long token, String[] uris, String[] paths,
                                              int[] grants, boolean canceled, String error);

    /** The token is transferred only when this method successfully posts the request. */
    public static void start(final Activity activity, final long token, final int mode,
                             final String mime, final String filename, final String directory,
                             final String title, final String initialUri,
                             final boolean multiple, final long maximumBytes, final boolean persist) {
        Handler handler = new Handler(activity.getMainLooper());
        if (!handler.post(new Runnable() {
            @Override public void run() {
                if (activity.isFinishing() || activity.isDestroyed()) {
                    nativeComplete(token, null, null, null, true, "");
                    return;
                }
                RequestFragment fragment = new RequestFragment();
                fragment.token.set(token);fragment.mode=mode;fragment.mime=mime;fragment.filename=filename;
                fragment.directory=directory;fragment.multiple=multiple;fragment.maximumBytes=maximumBytes;fragment.persist=persist;
                fragment.title=title;fragment.initialUri=initialUri;
                try {
                    activity.getFragmentManager().beginTransaction().add(fragment, null).commitNow();
                } catch (RuntimeException error) {
                    fragment.finish(null, null, null, false, "Cannot attach Android document picker");
                }
            }
        })) throw new IllegalStateException("Cannot post Android document picker request");
    }

    /** No native pointer is restored after process death or an Activity recreation. */
    public static final class RequestFragment extends Fragment {
        final AtomicLong token = new AtomicLong();
        int mode;String mime,filename,directory,title,initialUri;boolean multiple,persist;long maximumBytes;

        @Override public void onCreate(Bundle saved) {
            super.onCreate(saved);
            if (token.get()==0) { remove(); return; }
            try {
                Intent intent = new Intent(mode==0 ? Intent.ACTION_OPEN_DOCUMENT :
                                           mode==1 ? Intent.ACTION_CREATE_DOCUMENT : Intent.ACTION_OPEN_DOCUMENT_TREE);
                if (mode!=2) { intent.addCategory(Intent.CATEGORY_OPENABLE);intent.setType(mime); }
                if (mode==1 && !filename.isEmpty()) intent.putExtra(Intent.EXTRA_TITLE,filename);
                if (mode==0 && multiple) intent.putExtra(Intent.EXTRA_ALLOW_MULTIPLE,true);
                if (Build.VERSION.SDK_INT>=26 && !initialUri.isEmpty())
                    intent.putExtra(DocumentsContract.EXTRA_INITIAL_URI,Uri.parse(initialUri));
                intent.addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION | Intent.FLAG_GRANT_WRITE_URI_PERMISSION |
                                Intent.FLAG_GRANT_PERSISTABLE_URI_PERMISSION);
                startActivityForResult(title.isEmpty()?intent:Intent.createChooser(intent,title), 1);
            } catch (RuntimeException error) {
                finish(null,null,null,false,"Cannot launch Android document picker");
            }
        }

        @Override public void onActivityResult(int request, int result, Intent data) {
            super.onActivityResult(request,result,data);
            if (request!=1 || token.get()==0) return;
            if (result!=Activity.RESULT_OK) { finish(null,null,null,true,"");return; }
            if (data==null || getActivity()==null) { finish(null,null,null,false,"Android document result is empty");return; }
            final ArrayList<Uri> selected = new ArrayList<>();
            ClipData clip=data.getClipData();
            if (clip!=null) for (int i=0;i<clip.getItemCount();++i) selected.add(clip.getItemAt(i).getUri());
            else if (data.getData()!=null) selected.add(data.getData());
            if (selected.isEmpty() || selected.size()>256 || (!multiple && selected.size()!=1)) {
                finish(null,null,null,false,"Android document result has an invalid count");return;
            }
            for (Uri uri:selected) if (uri==null || !"content".equals(uri.getScheme())) {
                finish(null,null,null,false,"Android document provider returned an invalid URI");return;
            }
            final ContentResolver resolver=getActivity().getContentResolver();
            final int flags=data.getFlags();
            new Thread(new Runnable() {
                @Override public void run() { copyAndFinish(resolver,selected,flags); }
            },"iiGUI-document-copy").start();
        }

        private void copyAndFinish(ContentResolver resolver, ArrayList<Uri> uris, int flags) {
            ArrayList<File> copies=new ArrayList<>();
            try {
                final String[] uriValues=new String[uris.size()],paths=new String[uris.size()];
                final int[] grants=new int[uris.size()];long total=0;
                File folder=mode==2 ? null : new File(directory);
                if (folder!=null && (!folder.isAbsolute() || !folder.isDirectory()))
                    throw new IllegalStateException("Temporary directory is unavailable");
                for (int i=0;i<uris.size();++i) {
                    if (token.get()==0) throw new IllegalStateException("Document request was canceled");
                    Uri uri=uris.get(i);uriValues[i]=uri.toString();paths[i]="";
                    if (mode!=2) {
                        File copy=File.createTempFile("iigui-document-", ".tmp", folder);copies.add(copy);
                        if (mode==0) {
                            try (InputStream source=resolver.openInputStream(uri); FileOutputStream target=new FileOutputStream(copy)) {
                                if (source==null) throw new IllegalStateException("Document provider refused read access");
                                byte[] buffer=new byte[65536];int count;
                                while ((count=source.read(buffer))!=-1) {
                                    if (token.get()==0) throw new IllegalStateException("Document request was canceled");
                                    if (count>maximumBytes-total) throw new IllegalStateException("Documents exceed copy limit");
                                    target.write(buffer,0,count);total+=count;
                                }
                            }
                        }
                        paths[i]=copy.getAbsolutePath();
                    }
                    int granted=flags & (Intent.FLAG_GRANT_READ_URI_PERMISSION | Intent.FLAG_GRANT_WRITE_URI_PERMISSION);
                    grants[i]=granted;
                    if (persist && (flags & Intent.FLAG_GRANT_PERSISTABLE_URI_PERMISSION)!=0 && granted!=0) {
                        try { resolver.takePersistableUriPermission(uri,granted);grants[i]|=4; }
                        catch (SecurityException ignored) { /* Temporary grant remains visible in grants. */ }
                    }
                }
                if (!finish(uriValues,paths,grants,false,"")) for (File copy:copies) copy.delete();
            } catch (Exception error) {
                for (File copy:copies) copy.delete();
                finish(null,null,null,false,error.getMessage()==null ? "Cannot copy Android document" : error.getMessage());
            }
        }

        private boolean finish(String[] uris,String[] paths,int[] grants,boolean canceled,String error) {
            long owner=token.getAndSet(0);
            if (owner==0) return false;
            try { nativeComplete(owner,uris,paths,grants,canceled,error); }
            finally { remove(); }
            return true;
        }
        private void remove() {
            final Activity activity=getActivity();
            if (activity==null) return;
            new Handler(activity.getMainLooper()).post(new Runnable() { @Override public void run() {
                if (isAdded() && !activity.isDestroyed())
                    activity.getFragmentManager().beginTransaction().remove(RequestFragment.this).commitAllowingStateLoss();
            }});
        }
        @Override public void onDestroy() {
            if (token.get()!=0) finish(null,null,null,true,"");
            super.onDestroy();
        }
    }
}
