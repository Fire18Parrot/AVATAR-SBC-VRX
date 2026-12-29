// Shows what the Radxa receiver shows on its display, over the USB cable: the video (H.265 for Avatar, plain pictures for analog) and above it the menu and the OSD. Tap: buttons for the menu.
package io.github.fire18parrot.vrxview;
import android.app.Activity;
import android.content.Context;
import android.graphics.*;
import android.media.MediaCodec;
import android.media.MediaFormat;
import android.net.*;
import android.os.*;
import android.view.*;
import android.widget.*;
import java.io.*;
import java.net.*;
import java.nio.ByteBuffer;
public class Main extends Activity {
  // the address image/usbnet-pc gives the board
  // Labels as in docs/RESEARCH.md: [M] measured, [G] a guess. Tested on one phone (Xiaomi, Android 14) and in the emulator.
  static final String HOST = "10.55.0.1"; static final int PORT = 8080;
  volatile boolean run; volatile Network usb; volatile Socket sock; volatile Surface surface; volatile boolean analog; volatile Socket ms;
  SurfaceView sv, pic; volatile Surface asurf; TextView lat; TextView text; LinearLayout bar; Layer top; FrameLayout f; ConnectivityManager cm; Thread th, tm; final Handler ui = new Handler(Looper.getMainLooper());
  final ConnectivityManager.NetworkCallback cb = new ConnectivityManager.NetworkCallback() { @Override public void onAvailable(Network n) { usb = n; } @Override public void onLost(Network n) { if (n.equals(usb)) usb = null; } };

  /** menu and OSD of the receiver, drawn for 16:9 */
  // scale and crop come from the board with every layer: the video has to sit under the menu exactly as on the board's display
  static class Layer extends View { Bitmap b; int scale = 100; boolean crop; final Paint p = new Paint(Paint.FILTER_BITMAP_FLAG), k = new Paint(); Layer(Context c) { super(c); }
    @Override protected void onDraw(Canvas c) { synchronized (this) { if (b == null) return; int W = getWidth(), H = getHeight(); if (crop) { float w = H * scale / 100f * 4 / 3; k.setColor(Color.BLACK); c.drawRect(0, 0, (W - w) / 2, H, k); c.drawRect((W + w) / 2, 0, W, H, k); } c.drawBitmap(b, null, new Rect(0, 0, W, H), p); } } }

  volatile boolean sd;   // a recording of analog video is being played in Avatar mode: 4:3
  @Override protected void onCreate(Bundle s) { super.onCreate(s); getWindow().addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
    if (Build.VERSION.SDK_INT >= 28) { WindowManager.LayoutParams a = getWindow().getAttributes(); a.layoutInDisplayCutoutMode = WindowManager.LayoutParams.LAYOUT_IN_DISPLAY_CUTOUT_MODE_SHORT_EDGES; getWindow().setAttributes(a); }
    // by hand and not with layout rules: video, analog picture and menu have different shapes and must share one middle
    f = new FrameLayout(this) { @Override protected void onLayout(boolean c, int l, int t, int r, int b) { super.onLayout(c, l, t, r, b); int W = r - l, H = b - t, w = Math.min(W, H * 16 / 9), h = w * 9 / 16; top.layout((W - w) / 2, (H - h) / 2, (W + w) / 2, (H + h) / 2); h = h * top.scale / 100; w = sd ? h * 4 / 3 : h * 16 / 9; sv.layout((W - w) / 2, (H - h) / 2, (W + w) / 2, (H + h) / 2); w = h * 4 / 3; pic.layout((W - w) / 2, (H - h) / 2, (W + w) / 2, (H + h) / 2); } };
    // two surfaces: the video decoder keeps its one for ever once it was connected, plain pictures could not be drawn there any more
    f.setBackgroundColor(Color.BLACK); sv = new SurfaceView(this); f.addView(sv); pic = new SurfaceView(this); pic.setVisibility(View.GONE); f.addView(pic);
    pic.getHolder().addCallback(new SurfaceHolder.Callback() { public void surfaceCreated(SurfaceHolder h) { asurf = h.getSurface(); } public void surfaceChanged(SurfaceHolder h, int a, int b, int c) {} public void surfaceDestroyed(SurfaceHolder h) { asurf = null; drop(); } });
    lat = new TextView(this); lat.setTextColor(0xffffd200); lat.setShadowLayer(4, 0, 0, Color.BLACK); lat.setPadding(30, 10, 30, 10); lat.setVisibility(View.GONE);
    sv.getHolder().addCallback(new SurfaceHolder.Callback() { public void surfaceCreated(SurfaceHolder h) { surface = h.getSurface(); } public void surfaceChanged(SurfaceHolder h, int a, int b, int c) {} public void surfaceDestroyed(SurfaceHolder h) { surface = null; drop(); } });
    top = new Layer(this); f.addView(top);
    text = new TextView(this); text.setTextColor(Color.WHITE); text.setShadowLayer(4, 0, 0, Color.BLACK); text.setTextSize(16); text.setGravity(Gravity.CENTER); f.addView(text, new FrameLayout.LayoutParams(-1, -2, Gravity.TOP));
    // the letters of view/uinet.h, in the order of the buttons
    bar = new LinearLayout(this); bar.setOrientation(LinearLayout.VERTICAL); bar.setBackgroundColor(0xb0000000); bar.setVisibility(View.GONE); LinearLayout r1 = new LinearLayout(this); String[] n = {"\u25C4", "\u25B2", "\u25BC", "\u25BA", "OK", "Back", "Rec"}; for (int i = 0; i < 7; i++) { final char k = "ludr obR".replace(" ", "").charAt(i); Button q = new Button(this); q.setAllCaps(false); q.setText(n[i]); q.setTextSize(20); r1.addView(q, new LinearLayout.LayoutParams(0, -2, 1)); q.setOnClickListener(v -> key(k)); }
    bar.addView(lat); lat.setVisibility(View.VISIBLE); bar.addView(r1); f.addView(bar, new FrameLayout.LayoutParams(-1, -2, Gravity.BOTTOM)); f.setOnClickListener(v -> bar.setVisibility(bar.getVisibility() == View.VISIBLE ? View.GONE : View.VISIBLE)); setContentView(f);
    cm = getSystemService(ConnectivityManager.class); }
  void key(char c) { new Thread(() -> { Socket s = ms; if (s != null) try { s.getOutputStream().write(c); } catch (IOException e) { } }).start(); }
  @Override public boolean onKeyDown(int k, KeyEvent e) { int i = k == KeyEvent.KEYCODE_DPAD_UP ? 0 : k == KeyEvent.KEYCODE_DPAD_DOWN ? 1 : k == KeyEvent.KEYCODE_DPAD_LEFT ? 2 : k == KeyEvent.KEYCODE_DPAD_RIGHT ? 3 : k == KeyEvent.KEYCODE_ENTER || k == KeyEvent.KEYCODE_DPAD_CENTER ? 4 : k == KeyEvent.KEYCODE_DEL ? 5 : -1; if (i < 0) return super.onKeyDown(k, e); key("udlrob".charAt(i)); return true; }
  // not HTTP on purpose, see view/uinet.h
  /** port 8081: the finished layer, each time it changes: "AVUI", width, height, scale %, 4:3, bytes, then pairs (how often, premultiplied BGRA) */
  // no time limit for reading: the menu may stay the same for hours
  void menu() { while (run) { try (Socket s = open(8081)) { s.setSoTimeout(0); s.getOutputStream().write("AVUI1\n".getBytes()); ms = s; DataInputStream in = new DataInputStream(new BufferedInputStream(s.getInputStream(), 1 << 17)); byte[] h = new byte[24], d = new byte[0]; Bitmap[] b = new Bitmap[2]; int[] px = new int[0]; int k = 0;
        // the same limits as in tools/preview.py: a broken header must not reserve gigabytes. 8 bytes per pair
        while (run) { in.readFully(h); ByteBuffer q = ByteBuffer.wrap(h).order(java.nio.ByteOrder.LITTLE_ENDIAN); int w = q.getInt(4), ht = q.getInt(8), sc = q.getInt(12), cr = q.getInt(16), n = q.getInt(20); if (h[0] != 'A' || h[3] != 'I' || w < 16 || ht < 16 || w > 4096 || ht > 2304 || n < 0 || n > 8 * w * ht || n % 8 != 0) throw new IOException("format"); if (d.length < n) d = new byte[n]; in.readFully(d, 0, n);
          // the board sends BGRA words, Android's bitmap memory wants RGBA: red and blue change places
          if (px.length != w * ht) { px = new int[w * ht]; b[0] = Bitmap.createBitmap(w, ht, Bitmap.Config.ARGB_8888); b[1] = Bitmap.createBitmap(w, ht, Bitmap.Config.ARGB_8888); } java.nio.IntBuffer v = ByteBuffer.wrap(d, 0, n).order(java.nio.ByteOrder.LITTLE_ENDIAN).asIntBuffer(); int o = 0; while (v.hasRemaining()) { int c = v.get(), p = v.get(), e = Math.min(px.length, o + Math.max(0, c)); p = p & 0xff00ff00 | (p & 255) << 16 | p >> 16 & 255; java.util.Arrays.fill(px, o, e, p); o = e; }
          // two bitmaps in turn, so that the one being shown is never written to
          synchronized (top) { b[k].copyPixelsFromBuffer(java.nio.IntBuffer.wrap(px)); top.b = b[k]; top.crop = cr != 0; } k ^= 1; final boolean lay = top.scale != sc; top.scale = Math.max(20, Math.min(100, sc)); ui.post(() -> { if (lay) f.requestLayout(); top.invalidate(); }); }
      } catch (Exception e) { } ms = null; if (run) SystemClock.sleep(700); } }
  void full() { getWindow().getDecorView().setSystemUiVisibility(View.SYSTEM_UI_FLAG_IMMERSIVE_STICKY | View.SYSTEM_UI_FLAG_FULLSCREEN | View.SYSTEM_UI_FLAG_HIDE_NAVIGATION | View.SYSTEM_UI_FLAG_LAYOUT_FULLSCREEN | View.SYSTEM_UI_FLAG_LAYOUT_HIDE_NAVIGATION | View.SYSTEM_UI_FLAG_LAYOUT_STABLE); }
  @Override public void onWindowFocusChanged(boolean h) { super.onWindowFocusChanged(h); if (h) full(); }
  // without asking for a network without internet, Android gives no access to the cable at all. [M] Xiaomi's phones accept only adapters called eth*,
  // which is why image/usbnet-pc has the address it has
  @Override protected void onStart() { super.onStart(); full(); run = true;      // the cable has no internet: ask for exactly this kind of network, or Android sends everything over Wi-Fi
    cm.requestNetwork(new NetworkRequest.Builder().addTransportType(NetworkCapabilities.TRANSPORT_ETHERNET).removeCapability(NetworkCapabilities.NET_CAPABILITY_INTERNET).removeCapability(NetworkCapabilities.NET_CAPABILITY_TRUSTED).removeCapability(NetworkCapabilities.NET_CAPABILITY_NOT_VPN).build(), cb);
    th = new Thread(this::loop, "video"); th.start(); tm = new Thread(this::menu, "menu"); tm.start(); }
  @Override protected void onStop() { super.onStop(); run = false; drop(); try { cm.unregisterNetworkCallback(cb); } catch (Exception e) { } usb = null; try { th.join(1500); } catch (InterruptedException e) { } }
  void drop() { for (Socket s : new Socket[] {sock, run ? null : ms}) if (s != null) try { s.close(); } catch (IOException e) { } }
  void say(String t) { ui.post(() -> { text.setText(t); text.setVisibility(t.isEmpty() ? View.GONE : View.VISIBLE); }); }
  Socket open() throws IOException { return open(PORT); }
  // 1 MB: at the 24 Mbit/s of Avatar video a third of a second; more would only allow a longer queue
  Socket open(int port) throws IOException { Socket s = new Socket(); Network n = usb; if (n != null) n.bindSocket(s); s.setReceiveBufferSize(1 << 20); s.connect(new InetSocketAddress(HOST, port), 1500); s.setTcpNoDelay(true); s.setSoTimeout(4000); return s; }
  void loop() { while (run) { try (Socket s = open()) { sock = s; s.getOutputStream().write("GET /live.h265 HTTP/1.0\r\n\r\n".getBytes()); InputStream in = new BufferedInputStream(s.getInputStream(), 1 << 16); String l, type = ""; while (!(l = line(in)).isEmpty()) if (l.toLowerCase().startsWith("content-type:")) type = l;
        analog = type.contains("yuv4mpeg"); final boolean a = analog; ui.post(() -> { pic.setVisibility(a ? View.VISIBLE : View.GONE); sv.setVisibility(a ? View.GONE : View.VISIBLE); lat.setText(""); });
        if (a) plain(in, s.getOutputStream()); else hevc(in);
      // 30 seconds: the board's start
      } catch (Exception e) { if (run) say(e instanceof SocketTimeoutException && sock != null && sock.isConnected() ? "Connected, waiting for video" : usb == null ? "No USB connection to the Radxa.\nPlug it into the phone and wait about 30 seconds." : "Radxa found, waiting for video"); }
      sock = null; if (run) SystemClock.sleep(500); } }
  static String line(InputStream in) throws IOException { StringBuilder b = new StringBuilder(); for (int c; (c = in.read()) != '\n'; ) { if (c < 0) throw new EOFException(); if (c != '\r') b.append((char) c); if (b.length() > 2000) throw new IOException("line"); } return b.toString(); }

  // ---- analog: single fields, 4:2:0, each with the time its data came in. Only the newest one is drawn.
  /** board clock minus ours, in us */
  // shortest of 20 round trips, half of it taken as the way there: as in tools/preview.py
  long clock() { long best = Long.MAX_VALUE, off = 0; try (Socket s = open()) { InputStream in = s.getInputStream(); OutputStream o = s.getOutputStream(); o.write("GET /clock HTTP/1.0\r\n\r\n".getBytes()); while (!line(in).isEmpty()) { } for (int i = 0; i < 20; i++) { long a = System.nanoTime() / 1000; o.write('x'); long t = Long.parseLong(line(in)), b = System.nanoTime() / 1000; if (b - a < best) { best = b - a; off = t - (a + b) / 2; } } } catch (Exception e) { } return off; }
  void plain(InputStream is, OutputStream ack) throws IOException { DataInputStream in = new DataInputStream(is); String h = line(in); int w = 0, ht = 0; for (String t : h.split(" ")) { if (t.startsWith("W")) w = Integer.parseInt(t.substring(1)); if (t.startsWith("H")) ht = Integer.parseInt(t.substring(1)); } if (!h.startsWith("YUV4MPEG2") || w < 16 || ht < 16 || w > 1920 || ht > 1088) throw new IOException("format");
    final int W = w, H = ht, N = W * H * 3 / 2; byte[] f = new byte[N]; int[] px = new int[W * H]; Bitmap b = Bitmap.createBitmap(W, H, Bitmap.Config.ARGB_8888); Paint paint = new Paint(Paint.FILTER_BITMAP_FLAG); boolean first = true; final long off = clock(); long sum = 0, max = 0, t0 = SystemClock.elapsedRealtime(); int n = 0, skip = 0;
    // a byte back for every picture, before drawing: the board sends the next one while this one is drawn. Another complete picture waiting already:
    // this one is old, skip it
    while (run) { String fh = line(in); int xt = fh.indexOf("XT="); long born = xt < 0 ? 0 : Long.parseLong(fh.substring(xt + 3).trim()); in.readFully(f); ack.write(1); if (in.available() >= N) { skip++; continue; } final int uo = W * H, vo = uo + uo / 4;
      // BT.601, limited range, in whole numbers x 256 (298 = 1.164, 409 = 1.596, 208 = .813, 100 = .391, 516 = 2.018). Two pixels at a time, they share
      // their colour
      for (int y = 0; y < H; y++) { int o = y * W, c = (y >> 1) * (W / 2); for (int x = 0; x < W; x += 2, c++) { int u = (f[uo + c] & 255) - 128, v = (f[vo + c] & 255) - 128, r = 409 * v + 128, g = -100 * u - 208 * v + 128, q = 516 * u + 128; int Y = 298 * ((f[o + x] & 255) - 16); px[o + x] = 0xff000000 | cl(Y + r) << 16 | cl(Y + g) << 8 | cl(Y + q); Y = 298 * ((f[o + x + 1] & 255) - 16); px[o + x + 1] = 0xff000000 | cl(Y + r) << 16 | cl(Y + g) << 8 | cl(Y + q); } }
      b.setPixels(px, 0, W, 0, 0, W, H); Surface s = asurf; if (s == null || !s.isValid()) continue; try { Canvas c = s.lockHardwareCanvas(); c.drawBitmap(b, null, new Rect(0, 0, c.getWidth(), c.getHeight()), paint); s.unlockCanvasAndPost(c); } catch (IllegalStateException | IllegalArgumentException e) { continue; }
      long d = System.nanoTime() / 1000 + off - born; sum += d; max = Math.max(max, d); n++; if (first) { first = false; say(""); }
      long t = SystemClock.elapsedRealtime(); if (t - t0 >= 1000) { final String m = String.format(java.util.Locale.ROOT, "%.0f pictures/s, %.1f ms from the radio to the screen buffer (longest %.1f), %d skipped", n * 1000f / (t - t0), sum / 1000f / n, max / 1000f, skip); android.util.Log.i("vrxview", m); ui.post(() -> lat.setText(m)); sum = max = n = skip = 0; t0 = t; } } }
  static int cl(int v) { v >>= 8; return v < 0 ? 0 : v > 255 ? 255 : v; }

  // ---- Avatar: bare H.265; cut into pictures at the first slice of each
  // Pictures are cut here because Android's decoder wants whole ones, and the board sends a bare stream
  void hevc(InputStream in) throws Exception { while (run && surface == null) SystemClock.sleep(50); MediaCodec c = null; Thread out = null; final boolean[] go = {true}; byte[] b = new byte[4 << 20]; int n = 0, scan = 0; boolean slice = false;
    try { while (run) { int r = in.read(b, n, b.length - n); if (r <= 0) throw new EOFException(); n += r; int start = 0, i = scan;
        // begin: first slice of a picture (its first bit is set), or parameter sets and key-picture information (types 32 to 35 and 39) in front of one
        for (; i + 6 <= n; i++) { if (b[i] != 0 || b[i + 1] != 0 || b[i + 2] != 1) continue; int t = b[i + 3] >> 1 & 63; boolean vcl = t < 32, begin = vcl ? (b[i + 5] & 128) != 0 : t <= 35 || t == 39; if (slice && begin) { int e = i > start && b[i - 1] == 0 ? i - 1 : i;
              // 1280 x 720 is only the start value. KEY_LOW_LATENCY: the decoder gives pictures out without keeping any back; phones older than Android
              // 11 do not know it
              if (c == null) { MediaFormat m = MediaFormat.createVideoFormat("video/hevc", 1280, 720); m.setInteger(MediaFormat.KEY_MAX_INPUT_SIZE, 2 << 20); if (Build.VERSION.SDK_INT >= 30) m.setInteger(MediaFormat.KEY_LOW_LATENCY, 1); m.setInteger(MediaFormat.KEY_PRIORITY, 0); c = MediaCodec.createDecoderByType("video/hevc"); c.configure(m, surface, null, 0); c.start(); final MediaCodec d = c;
                // the newest decoded picture is shown at once, older ones are dropped. Under 1000 pixels wide = a recording of analog video, so 4:3
                out = new Thread(() -> { MediaCodec.BufferInfo x = new MediaCodec.BufferInfo(); boolean first = true; try { while (go[0]) { int k = d.dequeueOutputBuffer(x, 50000); if (k == MediaCodec.INFO_OUTPUT_FORMAT_CHANGED) { MediaFormat g = d.getOutputFormat(); int gw = g.containsKey("crop-right") ? g.getInteger("crop-right") - g.getInteger("crop-left") + 1 : g.getInteger(MediaFormat.KEY_WIDTH); boolean q = gw < 1000; if (q != sd) { sd = q; ui.post(() -> f.requestLayout()); } } if (k >= 0) { for (int z; (z = d.dequeueOutputBuffer(x, 0)) >= 0; k = z) d.releaseOutputBuffer(k, false); d.releaseOutputBuffer(k, System.nanoTime()); if (first) { first = false; say(""); } } } } catch (IllegalStateException z) { } }); out.start(); }
              // no free input for 200 ms: this picture is left out rather than let the queue grow
              int k = c.dequeueInputBuffer(200000); if (k >= 0) { ByteBuffer q = c.getInputBuffer(k); q.put(b, start, e - start); c.queueInputBuffer(k, 0, e - start, System.nanoTime() / 1000, 0); } start = e; slice = false; } if (vcl) slice = true; i += 2; }
        // 4 MB without the start of a next picture: this is not video
        if (start > 0) { System.arraycopy(b, start, b, 0, n - start); n -= start; i -= start; } scan = Math.max(0, i); if (n == b.length) throw new IOException("picture too big"); }
    } finally { go[0] = false; if (out != null) out.join(500); if (c != null) { try { c.stop(); } catch (IllegalStateException e) { } c.release(); } } }
}
