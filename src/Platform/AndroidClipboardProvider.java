package com.iisacc.iigui;

import android.content.ClipDescription;
import android.content.ContentProvider;
import android.content.ContentValues;
import android.content.Context;
import android.content.res.AssetFileDescriptor;
import android.database.Cursor;
import android.database.MatrixCursor;
import android.net.Uri;
import android.os.Bundle;
import android.os.ParcelFileDescriptor;
import android.provider.OpenableColumns;
import android.util.Base64;
import java.io.File;
import java.io.FileNotFoundException;
import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import java.util.Arrays;

/** Read-only provider for one explicitly staged clipboard item. */
public final class AndroidClipboardProvider extends ContentProvider {
    static final String PREFIX="iigui-clipboard-";
    static final String MIME_PREFIX="mime-";

    /** The framework supplies Context; the caller chooses an existing private parent. */
    static File checkedRoot(Context context,String path) throws java.io.IOException {
        if(context==null || path==null || path.isEmpty())throw new FileNotFoundException("Clipboard storage is missing");
        File root=new File(path).getCanonicalFile();
        String target=root.getPath(),files=context.getFilesDir().getCanonicalPath(),cache=context.getCacheDir().getCanonicalPath();
        if(!root.isDirectory() || !(target.equals(files)||target.startsWith(files+File.separator)||
            target.equals(cache)||target.startsWith(cache+File.separator)))
            throw new FileNotFoundException("Clipboard storage must be inside this application's private files or cache");
        return root;
    }
    /** MIME bytes become a single path segment and can never introduce traversal. */
    static String encoded(String mime) {
        return MIME_PREFIX+Base64.encodeToString(mime.getBytes(StandardCharsets.UTF_8),Base64.URL_SAFE|Base64.NO_WRAP|Base64.NO_PADDING);
    }
    /** Rejects expired, foreign or redirected items before resolving any file. */
    private File directory(Uri uri) throws java.io.IOException {
        if(uri==null || uri.getPathSegments().size()!=2 || !"clipboard".equals(uri.getPathSegments().get(0)))
            throw new FileNotFoundException("Invalid clipboard URI");
        String token=uri.getPathSegments().get(1);
        if(!token.matches("iigui-clipboard-[a-zA-Z0-9_-]{1,100}"))throw new FileNotFoundException("Invalid clipboard token");
        File root=checkedRoot(getContext(),uri.getQueryParameter("root"));
        File directory=new File(root,token).getCanonicalFile();
        if(!root.equals(directory.getParentFile()) || !directory.isDirectory())throw new FileNotFoundException("Clipboard item expired");
        return directory;
    }
    /** The item owns its immutable representation files until the app retires it. */
    private String[] types(Uri uri) {
        try {
            File[] files=directory(uri).listFiles();if(files==null || files.length>40)return new String[0];
            Arrays.sort(files);ArrayList<String> result=new ArrayList<>();
            for(File file:files) {
                String name=file.getName();if(!name.startsWith(MIME_PREFIX) || !file.isFile())continue;
                if(!directory(uri).equals(file.getCanonicalFile().getParentFile()))continue;
                String mime=new String(Base64.decode(name.substring(MIME_PREFIX.length()),Base64.URL_SAFE|Base64.NO_WRAP|Base64.NO_PADDING),StandardCharsets.UTF_8);
                if(!mime.isEmpty() && mime.length()<=160)result.add(mime);
            }
            return result.toArray(new String[0]);
        } catch(Exception ignored) { return new String[0]; }
    }
    @Override public boolean onCreate(){return true;}
    @Override public String getType(Uri uri){
        String[] types=types(uri);for(String type:types)if(type.startsWith("image/"))return type;
        return types.length==0 ? null : types[0];
    }
    @Override public String[] getStreamTypes(Uri uri,String filter){
        ArrayList<String> matches=new ArrayList<>();
        for(String type:types(uri))if(ClipDescription.compareMimeTypes(type,filter))matches.add(type);
        return matches.isEmpty()?null:matches.toArray(new String[0]);
    }
    /** Grants only read access to the matching representation; OS URI grants apply. */
    @Override public AssetFileDescriptor openTypedAssetFile(Uri uri,String mime,Bundle options) throws FileNotFoundException {
        try {
            String chosen=null;for(String candidate:types(uri))if(ClipDescription.compareMimeTypes(candidate,mime)){chosen=candidate;break;}
            if(chosen==null)throw new FileNotFoundException("Clipboard representation is unavailable");
            File directory=directory(uri),file=new File(directory,encoded(chosen)).getCanonicalFile();
            if(!directory.equals(file.getParentFile())||!file.isFile())throw new FileNotFoundException("Clipboard representation expired");
            return new AssetFileDescriptor(ParcelFileDescriptor.open(file,ParcelFileDescriptor.MODE_READ_ONLY),0,AssetFileDescriptor.UNKNOWN_LENGTH);
        }catch(FileNotFoundException error){throw error;}
        catch(Exception error){throw new FileNotFoundException("Cannot open clipboard representation");}
    }
    @Override public ParcelFileDescriptor openFile(Uri uri,String mode) throws FileNotFoundException {
        if(!"r".equals(mode))throw new FileNotFoundException("Clipboard provider is read-only");
        AssetFileDescriptor descriptor=openTypedAssetFile(uri,"*/*",null);
        return descriptor.getParcelFileDescriptor();
    }
    @Override public Cursor query(Uri uri,String[] projection,String selection,String[] args,String sort){
        String[] columns=projection==null?new String[]{OpenableColumns.DISPLAY_NAME}:projection;
        MatrixCursor result=new MatrixCursor(columns);Object[] row=new Object[columns.length];
        for(int i=0;i<columns.length;++i)if(OpenableColumns.DISPLAY_NAME.equals(columns[i]))row[i]="clipboard";
        result.addRow(row);return result;
    }
    @Override public Uri insert(Uri uri,ContentValues values){throw new UnsupportedOperationException("Clipboard provider is read-only");}
    @Override public int delete(Uri uri,String selection,String[] args){throw new UnsupportedOperationException("Clipboard provider is read-only");}
    @Override public int update(Uri uri,ContentValues values,String selection,String[] args){throw new UnsupportedOperationException("Clipboard provider is read-only");}
}
