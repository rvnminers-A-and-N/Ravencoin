// Copyright (c) 2026 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

package org.fullnode;

/** What the service last knew about the node. Immutable, replaced as a whole. */
final class Status {
    enum State { STOPPED, STARTING, RUNNING, STOPPING, FAILED }

    final State state;
    /** Why networking is paused, or what went wrong. Empty if there's nothing to say. */
    final String note;
    final String network;
    final String version;
    final long blocks;
    final long headers;
    final double progress;
    final int peers;
    final long storedBytes;
    final long freeBytes;
    final long receivedBytes;
    final long sentBytes;

    Status(State state, String note, String network, String version, long blocks, long headers, double progress,
            int peers, long storedBytes, long freeBytes, long receivedBytes, long sentBytes) {
        this.state = state;
        this.note = note;
        this.network = network;
        this.version = version;
        this.blocks = blocks;
        this.headers = headers;
        this.progress = progress;
        this.peers = peers;
        this.storedBytes = storedBytes;
        this.freeBytes = freeBytes;
        this.receivedBytes = receivedBytes;
        this.sentBytes = sentBytes;
    }

    static Status of(State state, String note, String network) {
        return new Status(state, note, network, "", -1, -1, 0, 0, -1, -1, 0, 0);
    }
}
