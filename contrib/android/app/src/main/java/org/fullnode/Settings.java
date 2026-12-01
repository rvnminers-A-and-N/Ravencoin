// Copyright (c) 2026 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

package org.fullnode;

import android.content.Context;
import android.content.SharedPreferences;

/** The user's settings. */
final class Settings {
    static final String[] NETWORKS = {"main", "test", "regtest"};
    static final int MIN_PRUNE_MIB = 550;

    private final SharedPreferences prefs;

    Settings(Context context) {
        prefs = context.getSharedPreferences("settings", Context.MODE_PRIVATE);
    }

    String network() {
        String network = prefs.getString("network", BuildConfig.DEFAULT_NETWORK);
        for (String known : NETWORKS) {
            if (known.equals(network)) return network;
        }
        return BuildConfig.DEFAULT_NETWORK;
    }

    boolean prune() { return prefs.getBoolean("prune", true); }

    int pruneMib() { return Math.max(MIN_PRUNE_MIB, prefs.getInt("prune_size", 2048)); }

    boolean unmeteredOnly() { return prefs.getBoolean("unmetered", true); }

    boolean chargingOnly() { return prefs.getBoolean("charging", false); }

    boolean stopOnLowBattery() { return prefs.getBoolean("low_battery", true); }

    boolean keepAwake() { return prefs.getBoolean("awake", true); }

    /** Off until the user asks for it: a phone is easily lost, and so is a wallet on it. */
    boolean wallet() { return prefs.getBoolean("wallet", false); }

    /** The user has started the node and not stopped it. */
    boolean wanted() { return prefs.getBoolean("wanted", false); }

    void set(String key, boolean value) { prefs.edit().putBoolean(key, value).apply(); }

    void set(String key, int value) { prefs.edit().putInt(key, value).apply(); }

    void set(String key, String value) { prefs.edit().putString(key, value).apply(); }
}
