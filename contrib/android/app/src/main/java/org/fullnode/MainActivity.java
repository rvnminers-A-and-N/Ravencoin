// Copyright (c) 2026 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

package org.fullnode;

import android.Manifest;
import android.app.Activity;
import android.content.Intent;
import android.content.pm.PackageManager;
import android.os.Build;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.text.Editable;
import android.text.TextWatcher;
import android.text.format.Formatter;
import android.view.View;
import android.view.WindowInsets;
import android.widget.AdapterView;
import android.widget.ArrayAdapter;
import android.widget.Button;
import android.widget.EditText;
import android.widget.ProgressBar;
import android.widget.Spinner;
import android.widget.Switch;
import android.widget.TextView;

import java.util.Arrays;
import java.util.Locale;

/** The only screen: status, start and stop, settings. */
public final class MainActivity extends Activity {
    private final Handler handler = new Handler(Looper.getMainLooper());
    private final Runnable refresher = this::refresh;
    private Settings settings;
    private TextView statusView;
    private TextView logView;
    private ProgressBar progressBar;
    private Button toggle;

    @Override
    protected void onCreate(Bundle saved) {
        super.onCreate(saved);
        setContentView(R.layout.main);
        settings = new Settings(this);
        statusView = findViewById(R.id.status);
        logView = findViewById(R.id.log);
        progressBar = findViewById(R.id.progress);
        toggle = findViewById(R.id.toggle);
        insets(findViewById(R.id.root));

        toggle.setOnClickListener(view -> {
            if (stopped()) {
                NodeService.start(this);
            } else {
                NodeService.stop(this);
            }
            refresh();
        });

        Spinner network = findViewById(R.id.network);
        ArrayAdapter<String> names =
                new ArrayAdapter<>(this, android.R.layout.simple_spinner_item, Settings.NETWORKS);
        names.setDropDownViewResource(android.R.layout.simple_spinner_dropdown_item);
        network.setAdapter(names);
        network.setSelection(Arrays.asList(Settings.NETWORKS).indexOf(settings.network()));
        network.setOnItemSelectedListener(new AdapterView.OnItemSelectedListener() {
            @Override
            public void onItemSelected(AdapterView<?> parent, View view, int position, long id) {
                settings.set("network", Settings.NETWORKS[position]);
            }

            @Override
            public void onNothingSelected(AdapterView<?> parent) {
            }
        });

        bind(R.id.prune, "prune", settings.prune());
        bind(R.id.unmetered, "unmetered", settings.unmeteredOnly());
        bind(R.id.charging, "charging", settings.chargingOnly());
        bind(R.id.low_battery, "low_battery", settings.stopOnLowBattery());
        bind(R.id.awake, "awake", settings.keepAwake());
        bind(R.id.wallet, "wallet", settings.wallet());

        EditText size = findViewById(R.id.prune_size);
        size.setText(String.valueOf(settings.pruneMib()));
        size.addTextChangedListener(new TextWatcher() {
            @Override
            public void beforeTextChanged(CharSequence text, int start, int count, int after) {
            }

            @Override
            public void onTextChanged(CharSequence text, int start, int before, int count) {
            }

            @Override
            public void afterTextChanged(Editable text) {
                if (text.length() > 0) settings.set("prune_size", Integer.parseInt(text.toString()));
            }
        });

        if (Build.VERSION.SDK_INT >= 33
                && checkSelfPermission(Manifest.permission.POST_NOTIFICATIONS) != PackageManager.PERMISSION_GRANTED) {
            requestPermissions(new String[] {Manifest.permission.POST_NOTIFICATIONS}, 0);
        }
        debugCommand(getIntent());
    }

    @Override
    protected void onNewIntent(Intent intent) {
        super.onNewIntent(intent);
        debugCommand(intent);
    }

    /** Debug builds only: lets a test drive the app over adb, on regtest only. */
    private void debugCommand(Intent intent) {
        if (!BuildConfig.DEBUG || intent == null) return;
        String command = intent.getStringExtra("command");
        if ("start".equals(command)) {
            settings.set("network", "regtest");
            settings.set("wallet", intent.getBooleanExtra("wallet", false));
            settings.set("low_battery", false);
            // After the first frame: the service has five seconds to show its notification, and a slow
            // device can spend those on drawing this screen.
            getWindow().getDecorView().post(() -> NodeService.start(this));
        } else if ("stop".equals(command)) {
            NodeService.stop(this);
        }
    }

    private void bind(int id, String key, boolean value) {
        Switch view = findViewById(id);
        view.setChecked(value);
        view.setOnCheckedChangeListener((button, checked) -> settings.set(key, checked));
    }

    private static void insets(View root) {
        root.setOnApplyWindowInsetsListener((view, all) -> {
            if (Build.VERSION.SDK_INT >= 30) {
                android.graphics.Insets bars = all.getInsets(WindowInsets.Type.systemBars()
                        | WindowInsets.Type.displayCutout() | WindowInsets.Type.ime());
                view.setPadding(bars.left, bars.top, bars.right, bars.bottom);
            }
            return all;
        });
    }

    @Override
    protected void onResume() {
        super.onResume();
        refresh();
    }

    @Override
    protected void onPause() {
        handler.removeCallbacks(refresher);
        super.onPause();
    }

    private boolean stopped() {
        Status.State state = NodeService.status(this).state;
        return state == Status.State.STOPPED || state == Status.State.FAILED;
    }

    private void refresh() {
        Status now = NodeService.status(this);
        StringBuilder text = new StringBuilder();
        text.append(BuildConfig.LABEL).append(' ').append(now.network).append(": ")
                .append(now.state.name().toLowerCase(Locale.ROOT));
        if (!now.note.isEmpty()) text.append('\n').append(now.note);
        if (now.state == Status.State.RUNNING) {
            text.append('\n').append(now.version);
            text.append("\nBlocks: ").append(now.blocks).append(" of ").append(now.headers)
                    .append(String.format(Locale.getDefault(), " (%.2f %%)", now.progress * 100));
            text.append("\nPeers: ").append(now.peers);
            text.append("\nStorage used: ").append(Formatter.formatFileSize(this, now.storedBytes))
                    .append(", free: ").append(Formatter.formatFileSize(this, now.freeBytes));
            text.append("\nData since start: ").append(Formatter.formatFileSize(this, now.receivedBytes))
                    .append(" received, ").append(Formatter.formatFileSize(this, now.sentBytes)).append(" sent");
        }
        if (!text.toString().contentEquals(statusView.getText())) statusView.setText(text);
        String log = NodeService.log();
        if (!log.contentEquals(logView.getText())) logView.setText(log);
        progressBar.setVisibility(now.state == Status.State.RUNNING ? View.VISIBLE : View.INVISIBLE);
        progressBar.setProgress((int) (now.progress * 10000));
        toggle.setText(stopped() ? R.string.start : R.string.stop);
        toggle.setEnabled(now.state != Status.State.STOPPING);
        handler.removeCallbacks(refresher);
        handler.postDelayed(refresher, 1000);
    }
}
