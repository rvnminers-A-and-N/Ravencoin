// Copyright (c) 2026 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

package org.fullnode;

import android.app.ActivityManager;
import android.app.Notification;
import android.app.NotificationChannel;
import android.app.NotificationManager;
import android.app.PendingIntent;
import android.app.Service;
import android.content.Context;
import android.content.Intent;
import android.content.IntentFilter;
import android.content.pm.ServiceInfo;
import android.net.ConnectivityManager;
import android.net.NetworkCapabilities;
import android.os.BatteryManager;
import android.os.Build;
import android.os.IBinder;
import android.os.PowerManager;
import android.os.StatFs;
import android.util.Log;

import org.json.JSONObject;

import java.io.BufferedReader;
import java.io.File;
import java.io.IOException;
import java.io.InputStreamReader;
import java.nio.charset.StandardCharsets;
import java.util.ArrayDeque;
import java.util.ArrayList;
import java.util.List;
import java.util.concurrent.TimeUnit;

/**
 * Runs the node as a child process, for as long as the user wants it to run.
 *
 * The process belongs to this foreground service: Android keeps it while the service
 * shows its notification, and the service stops it with the stop command, as a user
 * would on a computer. It's only killed if it doesn't end within STOP_SECONDS.
 */
public final class NodeService extends Service {
    static final String ACTION_START = "org.fullnode.START";
    static final String ACTION_STOP = "org.fullnode.STOP";

    private static final String TAG = "fullnode";
    private static final String CHANNEL = "node";
    private static final int NOTIFICATION = 1;
    private static final int POLL_SECONDS = 5;
    private static final int STOP_SECONDS = 300;
    private static final int LOW_BATTERY_PERCENT = 20;
    private static final int LOG_LINES = 30;
    /** Below this the node itself gives up (it needs 50 MB); stop in good order first. */
    private static final long MIN_FREE_BYTES = 300L << 20;

    private static volatile Status status;
    private static final ArrayDeque<String> LOG = new ArrayDeque<>();

    private final Object wake = new Object();
    private volatile boolean stopRequested;
    private volatile Thread worker;
    private String shownText = "";

    static Status status(Context context) {
        Status now = status;
        return now != null ? now : Status.of(Status.State.STOPPED, "", new Settings(context).network());
    }

    static String log() {
        synchronized (LOG) {
            return String.join("\n", LOG);
        }
    }

    static void start(Context context) {
        new Settings(context).set("wanted", true);
        context.startForegroundService(new Intent(context, NodeService.class).setAction(ACTION_START));
    }

    static void stop(Context context) {
        new Settings(context).set("wanted", false);
        if (status(context).state == Status.State.STOPPED || status(context).state == Status.State.FAILED) return;
        context.startForegroundService(new Intent(context, NodeService.class).setAction(ACTION_STOP));
    }

    @Override
    public IBinder onBind(Intent intent) {
        return null;
    }

    @Override
    public void onCreate() {
        super.onCreate();
        // As early as possible: Android ends the app if this takes more than a few seconds.
        getSystemService(NotificationManager.class).createNotificationChannel(
                new NotificationChannel(CHANNEL, getString(R.string.channel), NotificationManager.IMPORTANCE_LOW));
        showNotification();
    }

    private void showNotification() {
        Notification notification = notification(getString(R.string.app_name));
        if (Build.VERSION.SDK_INT >= 34) {
            startForeground(NOTIFICATION, notification, ServiceInfo.FOREGROUND_SERVICE_TYPE_SPECIAL_USE);
        } else {
            startForeground(NOTIFICATION, notification);
        }
    }

    @Override
    public int onStartCommand(Intent intent, int flags, int startId) {
        // Every startForegroundService() needs its own startForeground().
        showNotification();

        boolean stop = intent != null && ACTION_STOP.equals(intent.getAction());
        // The system restarts the service without an intent after it had to kill the app.
        if (stop || !new Settings(this).wanted()) {
            stopRequested = true;
            new Settings(this).set("wanted", false);
            synchronized (wake) {
                wake.notifyAll();
            }
            if (worker == null) finish();
            return START_NOT_STICKY;
        }
        if (worker == null) {
            stopRequested = false;
            Thread thread = new Thread(this::run, "node");
            worker = thread;
            thread.start();
        }
        return START_STICKY;
    }

    private void finish() {
        stopForeground(STOP_FOREGROUND_REMOVE);
        stopSelf();
    }

    private void publish(Status next) {
        status = next;
        String text;
        switch (next.state) {
            case RUNNING:
                text = next.note.isEmpty()
                        ? getString(R.string.app_name) + ": " + next.blocks + " / " + next.headers + ", " + next.peers + " peers"
                        : next.note;
                break;
            case FAILED:
                text = next.note;
                break;
            default:
                text = next.state.name().toLowerCase(java.util.Locale.ROOT);
        }
        if (!text.equals(shownText)) {
            shownText = text;
            if (BuildConfig.DEBUG) Log.i(TAG, next.network + " " + next.state + " " + text);
            if (next.state != Status.State.STOPPED) {
                getSystemService(NotificationManager.class).notify(NOTIFICATION, notification(text));
            }
        }
    }

    private Notification notification(String text) {
        PendingIntent open = PendingIntent.getActivity(this, 0, new Intent(this, MainActivity.class),
                PendingIntent.FLAG_IMMUTABLE);
        PendingIntent stop = PendingIntent.getForegroundService(this, 1,
                new Intent(this, NodeService.class).setAction(ACTION_STOP), PendingIntent.FLAG_IMMUTABLE);
        return new Notification.Builder(this, CHANNEL)
                .setSmallIcon(R.drawable.ic_node)
                .setContentTitle(getString(R.string.app_name))
                .setContentText(text)
                .setContentIntent(open)
                .setOngoing(true)
                .setOnlyAlertOnce(true)
                .addAction(new Notification.Action.Builder(null, getString(R.string.stop), stop).build())
                .build();
    }

    // The worker thread

    private void run() {
        Settings settings = new Settings(this);
        String network = settings.network();
        PowerManager.WakeLock awake = getSystemService(PowerManager.class)
                .newWakeLock(PowerManager.PARTIAL_WAKE_LOCK, "fullnode:node");
        String failure = null;
        try {
            publish(Status.of(Status.State.STARTING, "", network));
            if (settings.keepAwake()) awake.acquire();
            failure = runNode(settings, network);
        } catch (IOException | RuntimeException e) {
            Log.e(TAG, "node", e);
            failure = e.toString();
        } catch (InterruptedException e) {
            failure = "interrupted";
        } finally {
            if (awake.isHeld()) awake.release();
            settings.set("wanted", false);
            publish(Status.of(failure == null ? Status.State.STOPPED : Status.State.FAILED,
                    failure == null ? "" : failure, network));
            worker = null;
            getMainExecutor().execute(this::finish);
        }
    }

    /** Returns the reason if the node ended without being asked to. */
    private String runNode(Settings settings, String network) throws IOException, InterruptedException {
        File dataDir = new File(getFilesDir(), "node");
        File networkDir = networkDir(dataDir, network);
        if (!networkDir.isDirectory() && !networkDir.mkdirs()) throw new IOException("cannot create " + networkDir);
        Rpc rpc = new Rpc(networkDir, port(network));

        // Wait with the first start, rather than start without peers.
        for (String reason; (reason = pauseReason(settings, network)) != null && !stopRequested; ) {
            publish(Status.of(Status.State.STARTING, reason, network));
            pause(POLL_SECONDS);
        }
        if (stopRequested) return null;

        Process process = null;
        if (!answers(rpc)) {
            synchronized (LOG) {
                LOG.clear();
            }
            process = new ProcessBuilder(arguments(settings, network, dataDir))
                    .redirectErrorStream(true).directory(dataDir).start();
            process.getOutputStream().close();
            collect(process);
        } // else: a node from before the system restarted this service

        boolean networkActive = true;
        int failures = 0;
        String lowBattery = null;
        while (!stopRequested) {
            if (process != null && !process.isAlive()) return "the node ended, code " + process.exitValue();
            lowBattery = stopReason(settings);
            if (lowBattery != null) break;
            try {
                String reason = pauseReason(settings, network);
                if (networkActive != (reason == null)) {
                    rpc.call("setnetworkactive", reason == null);
                    networkActive = reason == null;
                }
                publish(query(rpc, network, networkDir, reason == null ? "" : reason));
                failures = 0;
            } catch (Rpc.Unavailable e) {
                if (process == null && ++failures > 5) return "the node ended";
                publish(Status.of(Status.State.STARTING, e.getMessage(), network));
            } catch (IOException e) {
                Log.w(TAG, "status: " + e.getMessage());
            }
            pause(POLL_SECONDS);
        }

        publish(Status.of(Status.State.STOPPING, "", network));
        shutDown(rpc, process);
        return lowBattery;
    }

    private static boolean answers(Rpc rpc) {
        try {
            rpc.call("uptime");
            return true;
        } catch (Rpc.Unavailable e) {
            return e.loading;
        } catch (IOException e) {
            return false;
        }
    }

    private void shutDown(Rpc rpc, Process process) throws InterruptedException {
        boolean asked = false;
        for (int waited = 0; waited < STOP_SECONDS; waited++) {
            if (process != null && process.waitFor(1, TimeUnit.SECONDS)) return;
            if (process == null) Thread.sleep(1000);
            try {
                if (!asked) {
                    rpc.call("stop");
                    asked = true;
                } else if (process == null) {
                    rpc.call("uptime");
                }
            } catch (IOException e) {
                if (process == null) return;
                // Too early for a command. The signal means the same.
                if (!asked && waited == 5) {
                    process.destroy();
                    asked = true;
                }
            }
        }
        if (process != null) process.destroyForcibly();
    }

    private Status query(Rpc rpc, String network, File networkDir, String note) throws IOException {
        JSONObject chain = rpc.object("getblockchaininfo");
        JSONObject net = rpc.object("getnetworkinfo");
        JSONObject totals = rpc.object("getnettotals");
        return new Status(Status.State.RUNNING, note, network, net.optString("subversion"),
                chain.optLong("blocks"), chain.optLong("headers"), chain.optDouble("verificationprogress", 0),
                net.optInt("connections"), size(networkDir, network), free(networkDir),
                totals.optLong("totalbytesrecv"), totals.optLong("totalbytessent"));
    }

    private List<String> arguments(Settings settings, String network, File dataDir) {
        List<String> args = new ArrayList<>();
        args.add(getApplicationInfo().nativeLibraryDir + "/lib" + BuildConfig.DAEMON + ".so");
        args.add("-datadir=" + dataDir);
        args.add("-server=1");
        args.add("-rpcport=" + port(network));
        args.add("-rpcbind=127.0.0.1");
        args.add("-rpcallowip=127.0.0.1");
        args.add("-printtoconsole=0");
        args.add("-shrinkdebugfile=1");
        // A phone is behind its provider's or its owner's router.
        args.add("-listen=0");
        args.add("-upnp=0");
        args.add("-maxconnections=10");
        args.add("-maxmempool=50");
        args.add("-dbcache=" + cacheMib());
        args.add("-par=" + Math.max(1, Math.min(4, Runtime.getRuntime().availableProcessors() / 2)));
        if (settings.prune()) args.add("-prune=" + settings.pruneMib());
        if (!settings.wallet()) args.add("-disablewallet");
        if (network.equals("test")) args.add("-testnet");
        if (network.equals("regtest")) {
            args.add("-regtest");
            args.add("-connect=0");
            args.add("-dnsseed=0");
        }
        return args;
    }

    /** A sixteenth of the memory, between 50 and 450 MiB. The proof of work cache comes on top. */
    private long cacheMib() {
        ActivityManager.MemoryInfo memory = new ActivityManager.MemoryInfo();
        getSystemService(ActivityManager.class).getMemoryInfo(memory);
        return Math.max(50, Math.min(450, (memory.totalMem >> 20) / 16));
    }

    static int port(String network) {
        switch (network) {
            case "test": return BuildConfig.TEST_PORT;
            case "regtest": return BuildConfig.REGTEST_PORT;
            default: return BuildConfig.MAIN_PORT;
        }
    }

    private static File networkDir(File dataDir, String network) {
        switch (network) {
            case "test": return new File(dataDir, BuildConfig.TEST_DIR);
            case "regtest": return new File(dataDir, BuildConfig.REGTEST_DIR);
            default: return dataDir;
        }
    }

    /** Why the node should have no connections now, or null. */
    private String pauseReason(Settings settings, String network) {
        if (settings.chargingOnly() && !charging()) return "Paused: not charging";
        if (network.equals("regtest")) return null;
        if (settings.unmeteredOnly()) {
            ConnectivityManager connectivity = getSystemService(ConnectivityManager.class);
            NetworkCapabilities now = connectivity.getNetworkCapabilities(connectivity.getActiveNetwork());
            if (now == null) return "Paused: no network";
            if (!now.hasCapability(NetworkCapabilities.NET_CAPABILITY_NOT_METERED)) return "Paused: metered network";
        }
        return null;
    }

    /** Why the node should stop now, or null. */
    private String stopReason(Settings settings) {
        if (free(getFilesDir()) < MIN_FREE_BYTES) return "Stopped: storage is nearly full";
        if (settings.stopOnLowBattery() && !charging()) {
            int percent = getSystemService(BatteryManager.class).getIntProperty(BatteryManager.BATTERY_PROPERTY_CAPACITY);
            if (percent > 0 && percent < LOW_BATTERY_PERCENT) return "Stopped: battery at " + percent + " %";
        }
        return null;
    }

    private boolean charging() {
        Intent battery = registerReceiver(null, new IntentFilter(Intent.ACTION_BATTERY_CHANGED));
        return battery == null || battery.getIntExtra(BatteryManager.EXTRA_PLUGGED, 0) != 0;
    }

    private static long free(File dir) {
        return new StatFs(dir.getPath()).getAvailableBytes();
    }

    /** The main network's directory contains those of the others. */
    private static long size(File dir, String network) {
        long sum = 0;
        File[] files = dir.listFiles();
        if (files == null) return 0;
        for (File file : files) {
            if (file.isFile()) {
                sum += file.length();
            } else if (!network.equals("main")
                    || !(file.getName().equals(BuildConfig.TEST_DIR) || file.getName().equals(BuildConfig.REGTEST_DIR))) {
                sum += size(file, "");
            }
        }
        return sum;
    }

    private void collect(Process process) {
        Thread thread = new Thread(() -> {
            try (BufferedReader reader = new BufferedReader(
                    new InputStreamReader(process.getInputStream(), StandardCharsets.UTF_8))) {
                for (String line; (line = reader.readLine()) != null; ) {
                    synchronized (LOG) {
                        LOG.add(line);
                        while (LOG.size() > LOG_LINES) LOG.remove();
                    }
                    if (BuildConfig.DEBUG) Log.i(TAG, "node: " + line);
                }
            } catch (IOException e) {
                // The process has ended.
            }
        }, "node output");
        thread.setDaemon(true);
        thread.start();
    }

    private void pause(int seconds) throws InterruptedException {
        synchronized (wake) {
            if (!stopRequested) wake.wait(seconds * 1000L);
        }
    }
}
