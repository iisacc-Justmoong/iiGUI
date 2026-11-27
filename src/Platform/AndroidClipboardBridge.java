package com.iisacc.iigui;

import android.app.Activity;
import android.content.ClipData;
import android.content.ClipDescription;
import android.content.ClipboardManager;
import android.content.Context;
import android.content.pm.ProviderInfo;
import android.content.res.AssetFileDescriptor;
import android.net.Uri;
import java.io.ByteArrayOutputStream;
import java.io.File;
import java.io.FileOutputStream;
import java.io.InputStream;
import java.nio.charset.StandardCharsets;
import java.util.ArrayList;

/** OS clipboard endpoint. The caller owns the explicit private staging root. */
public final class AndroidClipboardBridge {
    // Two text aliases, image, custom data, and escaped file URIs each have
    // independent limits in the C++ payload contract.
    private static final long LIMIT=(4L*64+32)*1024*1024;
    private AndroidClipboardBridge() {}
    public static final class Result {
        public final String[] types;public final byte[][] data;
        Result(ArrayList<String> types,ArrayList<byte[]> data){
            this.types=types.toArray(new String[0]);this.data=data.toArray(new byte[0][]);
        }
    }
    /** Stages the complete batch before publication; a failed publication removes only its own files. */
    public static void write(Activity activity,String authority,String directory,String[] names,byte[][] data) throws Exception {
        if(activity==null || authority==null || authority.isEmpty() || names==null || data==null || names.length!=data.length || names.length>40)
            throw new IllegalArgumentException("Invalid Android clipboard batch");
        ClipboardManager clipboard=(ClipboardManager)activity.getSystemService(Context.CLIPBOARD_SERVICE);
        if(clipboard==null)throw new IllegalStateException("Clipboard service is unavailable");
        ProviderInfo provider=activity.getPackageManager().resolveContentProvider(authority,0);
        if(provider==null || !activity.getPackageName().equals(provider.packageName) ||
           !"com.iisacc.iigui.AndroidClipboardProvider".equals(provider.name) ||
           provider.exported || !provider.grantUriPermissions)
            throw new IllegalStateException("Clipboard provider is missing or has unsafe URI grant settings");
        File requested=new File(directory).getAbsoluteFile();
        File root=AndroidClipboardProvider.checkedRoot(activity,requested.getParent());
        if(!requested.getName().matches("iigui-clipboard-[a-zA-Z0-9_-]{1,100}"))
            throw new IllegalArgumentException("Clipboard staging name must be chosen by the caller");
        File item=new File(root,requested.getName());
        if(!item.mkdir())throw new IllegalStateException("Cannot stage Android clipboard");
        boolean published=false;
        try {
            long total=0;String text=null;
            for(int i=0;i<names.length;++i){
                if(names[i]==null||names[i].isEmpty()||names[i].length()>160||data[i]==null||data[i].length>LIMIT-total)
                    throw new IllegalArgumentException("Invalid Android clipboard representation");
                total+=data[i].length;
                File file=new File(item,AndroidClipboardProvider.encoded(names[i]));
                if(file.exists())throw new IllegalArgumentException("Duplicate Android clipboard representation");
                try(FileOutputStream stream=new FileOutputStream(file)){stream.write(data[i]);}
                if("text/plain".equals(names[i]))text=new String(data[i],StandardCharsets.UTF_8);
            }
            if(names.length==0){if(!item.delete())throw new IllegalStateException("Cannot retire empty clipboard staging");
                clipboard.setPrimaryClip(ClipData.newPlainText("",""));published=true;return;}
            Uri uri=new Uri.Builder().scheme("content").authority(authority).appendPath("clipboard").appendPath(item.getName())
                .appendQueryParameter("root",root.getPath()).build();
            ClipDescription description=new ClipDescription("iiGUI",names);
            clipboard.setPrimaryClip(new ClipData(description,new ClipData.Item(text,null,uri)));
            published=true;
        } finally {
            if(!published){File[] files=item.listFiles();if(files!=null)for(File file:files)file.delete();item.delete();}
        }
    }
    /** Pulls only requested MIME streams under bounded per-item and total budgets. */
    public static Result read(Activity activity,String[] names) throws Exception {
        if(activity==null||names==null||names.length>40)throw new IllegalArgumentException("Invalid Android clipboard request");
        ClipboardManager clipboard=(ClipboardManager)activity.getSystemService(Context.CLIPBOARD_SERVICE);
        if(clipboard==null)throw new IllegalStateException("Clipboard service is unavailable");
        ClipData clip=clipboard.getPrimaryClip();ArrayList<String> types=new ArrayList<>();ArrayList<byte[]> data=new ArrayList<>();
        if(clip==null)return new Result(types,data);
        if(clip.getItemCount()>256)throw new IllegalStateException("Clipboard contains too many items");
        long total=0;
        for(String name:names){
            if(name==null||name.isEmpty()||name.length()>160)throw new IllegalArgumentException("Invalid Android clipboard MIME");
            byte[] bytes=null;
            for(int i=0;i<clip.getItemCount()&&bytes==null;++i){
                ClipData.Item item=clip.getItemAt(i);Uri uri=item.getUri();
                if(uri!=null && clip.getDescription().hasMimeType(name)){
                    try(AssetFileDescriptor descriptor=activity.getContentResolver().openTypedAssetFileDescriptor(uri,name,null)){
                        if(descriptor!=null)try(InputStream source=descriptor.createInputStream();ByteArrayOutputStream target=new ByteArrayOutputStream()){
                            byte[] buffer=new byte[65536];int count;
                            while((count=source.read(buffer))!=-1){
                                if(count>LIMIT-total-target.size() || count>64L*1024*1024-target.size())throw new IllegalStateException("Clipboard exceeds its byte budget");
                                target.write(buffer,0,count);
                            }
                            bytes=target.toByteArray();
                        }
                    }catch(java.io.FileNotFoundException ignored){}
                }
                if(bytes==null && ("text/plain".equals(name)||"text/plain;charset=utf-8".equals(name)) && item.getText()!=null)
                    bytes=item.getText().toString().getBytes(StandardCharsets.UTF_8);
            }
            if(bytes!=null){if(bytes.length>LIMIT-total)throw new IllegalStateException("Clipboard exceeds its byte budget");
                total+=bytes.length;types.add(name);data.add(bytes);}
        }
        return new Result(types,data);
    }
}
