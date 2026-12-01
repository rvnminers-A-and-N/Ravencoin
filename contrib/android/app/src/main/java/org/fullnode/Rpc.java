// Copyright (c) 2026 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

package org.fullnode;

import org.json.JSONArray;
import org.json.JSONException;
import org.json.JSONObject;

import java.io.ByteArrayOutputStream;
import java.io.File;
import java.io.IOException;
import java.io.InputStream;
import java.net.HttpURLConnection;
import java.net.Proxy;
import java.net.URL;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.util.Base64;

/** JSON-RPC to the node on the loopback interface, with the cookie from its data directory. */
final class Rpc {
    /** The node doesn't answer, or not yet. */
    static final class Unavailable extends IOException {
        /** It runs, but is still loading. */
        final boolean loading;

        Unavailable(String message, Throwable cause, boolean loading) {
            super(message, cause);
            this.loading = loading;
        }
    }

    private final File cookie;
    private final int port;

    Rpc(File networkDir, int port) {
        this.cookie = new File(networkDir, ".cookie");
        this.port = port;
    }

    JSONObject object(String method, Object... params) throws IOException {
        Object result = call(method, params);
        if (!(result instanceof JSONObject)) throw new IOException(method + ": no object");
        return (JSONObject) result;
    }

    Object call(String method, Object... params) throws IOException {
        String credentials;
        try {
            credentials = new String(Files.readAllBytes(cookie.toPath()), StandardCharsets.UTF_8);
        } catch (IOException e) {
            throw new Unavailable("no cookie yet", e, false);
        }
        HttpURLConnection connection =
                (HttpURLConnection) new URL("http://127.0.0.1:" + port + "/").openConnection(Proxy.NO_PROXY);
        try {
            connection.setConnectTimeout(5000);
            connection.setReadTimeout(60000);
            connection.setRequestMethod("POST");
            connection.setRequestProperty("Content-Type", "application/json");
            connection.setRequestProperty("Authorization", "Basic "
                    + Base64.getEncoder().encodeToString(credentials.getBytes(StandardCharsets.UTF_8)));
            connection.setDoOutput(true);
            byte[] request = new JSONObject().put("id", "app").put("method", method)
                    .put("params", new JSONArray(params)).toString().getBytes(StandardCharsets.UTF_8);
            connection.setFixedLengthStreamingMode(request.length);
            try {
                connection.getOutputStream().write(request);
            } catch (IOException e) {
                throw new Unavailable("not listening", e, false);
            }
            int code = connection.getResponseCode();
            InputStream in = code == 200 ? connection.getInputStream() : connection.getErrorStream();
            JSONObject reply = new JSONObject(in == null ? "{}" : read(in));
            JSONObject error = reply.optJSONObject("error");
            if (error != null) {
                if (error.optInt("code") == -28) throw new Unavailable(error.optString("message"), null, true);
                throw new IOException(method + ": " + error.optString("message"));
            }
            if (code != 200) throw new IOException(method + ": HTTP " + code);
            return reply.opt("result");
        } catch (JSONException e) {
            throw new IOException(method + ": bad answer", e);
        } finally {
            connection.disconnect();
        }
    }

    private static String read(InputStream in) throws IOException {
        ByteArrayOutputStream out = new ByteArrayOutputStream();
        byte[] buffer = new byte[8192];
        for (int n; (n = in.read(buffer)) > 0; ) out.write(buffer, 0, n);
        return new String(out.toByteArray(), StandardCharsets.UTF_8);
    }
}
