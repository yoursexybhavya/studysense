package com.studysense.app;

import android.Manifest;
import android.annotation.SuppressLint;
import android.app.Activity;
import android.bluetooth.BluetoothAdapter;
import android.bluetooth.BluetoothDevice;
import android.bluetooth.BluetoothGatt;
import android.bluetooth.BluetoothGattCallback;
import android.bluetooth.BluetoothGattCharacteristic;
import android.bluetooth.BluetoothGattDescriptor;
import android.bluetooth.BluetoothGattService;
import android.bluetooth.BluetoothManager;
import android.bluetooth.BluetoothProfile;
import android.bluetooth.le.BluetoothLeScanner;
import android.bluetooth.le.ScanCallback;
import android.bluetooth.le.ScanRecord;
import android.bluetooth.le.ScanResult;
import android.bluetooth.le.ScanSettings;
import android.content.BroadcastReceiver;
import android.content.Context;
import android.content.Intent;
import android.content.IntentFilter;
import android.content.pm.PackageManager;
import android.location.LocationManager;
import android.os.Build;
import android.os.Handler;
import android.os.Looper;
import android.os.ParcelUuid;
import java.lang.reflect.Method;
import java.nio.charset.StandardCharsets;
import java.util.ArrayDeque;
import java.util.ArrayList;
import java.util.List;
import java.util.UUID;

@SuppressLint("MissingPermission")
final class StudySenseBleClient {
    static final UUID SERVICE_UUID = UUID.fromString("4fafc201-1fb5-459e-8fcc-c5c9c331914b");
    static final UUID STATUS_UUID = UUID.fromString("beb5483e-36e1-4688-b7f5-ea07361b26a8");
    static final UUID CMD_UUID = UUID.fromString("82896244-0853-4e43-996c-850c5a6c7b21");
    static final UUID PROFILES_UUID = UUID.fromString("f3b6a910-4c72-4d38-b5e1-98a42c1d0f3a");
    private static final UUID CCCD_UUID = UUID.fromString("00002902-0000-1000-8000-00805f9b34fb");

    static final int REQ_BLE_PERMS = 1005;
    static final int REQ_ENABLE_BT = 1006;
    private static final int MAX_CONNECT_ATTEMPTS = 3;

    interface Callback {
        void onState(String state, String detail);
        void onStatusPayload(String payload);
        void onProfilesPayload(String payload);
    }

    private final Activity activity;
    private final Callback callback;
    private final Handler handler = new Handler(Looper.getMainLooper());
    private final ArrayDeque<Runnable> gattQueue = new ArrayDeque<>();

    private BluetoothLeScanner scanner;
    private BluetoothGatt bluetoothGatt;
    private BluetoothDevice targetDevice;
    private String targetDeviceName = "StudyMonitor";
    private BluetoothGattCharacteristic cmdChar;

    private volatile boolean connected = false;
    private boolean scanning = false;
    private boolean pendingConnect = false;
    private boolean userDisconnected = false;
    private boolean servicesStarted = false;
    private boolean servicesReady = false;
    private boolean gattBusy = false;
    private int connectAttempts = 0;
    private boolean receiverRegistered = false;

    private final Runnable bondedFallbackTask = this::tryBondedFallback;
    private final Runnable scanTimeoutTask = this::onScanTimeout;
    private final Runnable mtuFallbackTask = this::triggerDiscoveryIfNeeded;
    private final Runnable opTimeoutTask = this::finishOp;
    private Runnable pendingConnectRunnable;
    private Runnable retryConnectRunnable;

    private final BroadcastReceiver btStateReceiver = new BroadcastReceiver() {
        @Override
        public void onReceive(Context context, Intent intent) {
            if (intent == null || !BluetoothAdapter.ACTION_STATE_CHANGED.equals(intent.getAction())) return;
            int state = intent.getIntExtra(BluetoothAdapter.EXTRA_STATE, BluetoothAdapter.ERROR);
            if (state == BluetoothAdapter.STATE_TURNING_OFF || state == BluetoothAdapter.STATE_OFF) {
                handler.post(() -> handleAdapterDisabled());
            }
        }
    };

    StudySenseBleClient(Activity activity, Callback callback) {
        this.activity = activity;
        this.callback = callback;
        IntentFilter filter = new IntentFilter(BluetoothAdapter.ACTION_STATE_CHANGED);
        try {
            if (Build.VERSION.SDK_INT >= 33) {
                activity.registerReceiver(btStateReceiver, filter, Context.RECEIVER_EXPORTED);
            } else {
                activity.registerReceiver(btStateReceiver, filter);
            }
            receiverRegistered = true;
        } catch (Exception ignored) {}
    }

    private boolean isBluetoothEnabled() {
        BluetoothManager bm = (BluetoothManager) activity.getSystemService(Context.BLUETOOTH_SERVICE);
        BluetoothAdapter adapter = bm != null ? bm.getAdapter() : null;
        return adapter != null && adapter.isEnabled();
    }

    private void handleAdapterDisabled() {
        boolean wasActive = connected || scanning || pendingConnect || targetDevice != null || bluetoothGatt != null;
        pendingConnect = false;
        userDisconnected = true;
        disconnectInternal(wasActive, "Bluetooth turned off");
    }

    boolean isConnected() {
        if (!connected) return false;
        if (!isBluetoothEnabled()) {
            handler.post(this::handleAdapterDisabled);
            return false;
        }
        return true;
    }

    void connect() {
        handler.post(() -> {
            userDisconnected = false;
            if (!ensurePermissions()) {
                pendingConnect = true;
                callback.onState("scanning", "Requesting Android Bluetooth permissions...");
                return;
            }
            BluetoothManager bm = (BluetoothManager) activity.getSystemService(Context.BLUETOOTH_SERVICE);
            BluetoothAdapter adapter = bm != null ? bm.getAdapter() : null;
            if (adapter == null) {
                callback.onState("error", "Bluetooth hardware unavailable on this device");
                return;
            }
            if (!adapter.isEnabled()) {
                pendingConnect = true;
                callback.onState("connecting", "Requesting Bluetooth activation...");
                activity.startActivityForResult(new Intent(BluetoothAdapter.ACTION_REQUEST_ENABLE), REQ_ENABLE_BT);
                return;
            }
            if (Build.VERSION.SDK_INT < 31 && !isLocationEnabled()) {
                callback.onState("error", "Turn ON Location (GPS) so Android can scan StudyMonitor BLE");
                return;
            }
            disconnectInternal(false);

            BluetoothDevice alreadyConnected = findAlreadyConnectedGattDevice(bm);
            if (alreadyConnected != null) {
                connectAttempts = 0;
                connectDevice(alreadyConnected, extractName(alreadyConnected, null), false);
                return;
            }
            startScan(adapter);
        });
    }

    void write(String payload) {
        if (payload == null) return;
        handler.post(() -> {
            if (!isBluetoothEnabled()) {
                handleAdapterDisabled();
                return;
            }
            if (!connected || bluetoothGatt == null || cmdChar == null) return;
            byte[] bytes = payload.getBytes(StandardCharsets.UTF_8);
            int props = cmdChar.getProperties();
            int writeType = (props & BluetoothGattCharacteristic.PROPERTY_WRITE) != 0
                    ? BluetoothGattCharacteristic.WRITE_TYPE_DEFAULT
                    : BluetoothGattCharacteristic.WRITE_TYPE_NO_RESPONSE;
            enqueueOp(() -> {
                if (bluetoothGatt == null || cmdChar == null) {
                    finishOp();
                    return;
                }
                if (Build.VERSION.SDK_INT >= 33) {
                    int rc = bluetoothGatt.writeCharacteristic(cmdChar, bytes, writeType);
                    if (rc != 0) finishOp();
                } else {
                    cmdChar.setWriteType(writeType);
                    cmdChar.setValue(bytes);
                    if (!bluetoothGatt.writeCharacteristic(cmdChar)) finishOp();
                }
            });
        });
    }

    void disconnect() {
        handler.post(() -> {
            userDisconnected = true;
            disconnectInternal(true);
        });
    }

    void destroy() {
        if (receiverRegistered) {
            receiverRegistered = false;
            try { activity.unregisterReceiver(btStateReceiver); } catch (Exception ignored) {}
        }
        disconnect();
    }

    void handlePermissionsResult(int requestCode) {
        if (requestCode == REQ_BLE_PERMS && pendingConnect) {
            pendingConnect = false;
            if (hasPermissions()) {
                connect();
            } else {
                callback.onState("error", "Allow Nearby Devices / Bluetooth permission in Android Settings");
            }
        }
    }

    void handleEnableBtResult(int requestCode, int resultCode) {
        if (requestCode == REQ_ENABLE_BT && pendingConnect) {
            pendingConnect = false;
            if (resultCode == Activity.RESULT_OK) {
                connect();
            } else {
                callback.onState("error", "Bluetooth must be turned ON to connect");
            }
        }
    }

    private boolean isLocationEnabled() {
        try {
            LocationManager lm = (LocationManager) activity.getSystemService(Context.LOCATION_SERVICE);
            if (lm == null) return true;
            if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.P) {
                return lm.isLocationEnabled();
            }
            return lm.isProviderEnabled(LocationManager.GPS_PROVIDER)
                    || lm.isProviderEnabled(LocationManager.NETWORK_PROVIDER);
        } catch (Exception e) {
            return true;
        }
    }

    private BluetoothDevice findAlreadyConnectedGattDevice(BluetoothManager bm) {
        if (bm == null) return null;
        try {
            for (BluetoothDevice dev : bm.getConnectedDevices(BluetoothProfile.GATT)) {
                String n = dev.getName();
                if (n != null && n.toLowerCase().startsWith("study")) {
                    return dev;
                }
            }
        } catch (Exception ignored) {}
        return null;
    }

    private boolean hasPermissions() {
        for (String p : requiredPermissions()) {
            if (activity.checkSelfPermission(p) != PackageManager.PERMISSION_GRANTED) return false;
        }
        return true;
    }

    private boolean ensurePermissions() {
        List<String> missing = new ArrayList<>();
        for (String p : requiredPermissions()) {
            if (activity.checkSelfPermission(p) != PackageManager.PERMISSION_GRANTED) missing.add(p);
        }
        if (missing.isEmpty()) return true;
        activity.requestPermissions(missing.toArray(new String[0]), REQ_BLE_PERMS);
        return false;
    }

    private static List<String> requiredPermissions() {
        List<String> perms = new ArrayList<>();
        if (Build.VERSION.SDK_INT >= 31) {
            perms.add(Manifest.permission.BLUETOOTH_SCAN);
            perms.add(Manifest.permission.BLUETOOTH_CONNECT);
        } else {
            perms.add(Manifest.permission.ACCESS_FINE_LOCATION);
        }
        return perms;
    }

    private void startScan(BluetoothAdapter adapter) {
        scanner = adapter.getBluetoothLeScanner();
        if (scanner == null) {
            callback.onState("error", "BLE scanner unavailable");
            return;
        }
        scanning = true;
        callback.onState("scanning", "Scanning Bluetooth for StudyMonitor...");
        ScanSettings settings = new ScanSettings.Builder()
                .setScanMode(ScanSettings.SCAN_MODE_LOW_LATENCY)
                .setCallbackType(ScanSettings.CALLBACK_TYPE_ALL_MATCHES)
                .setMatchMode(ScanSettings.MATCH_MODE_AGGRESSIVE)
                .build();
        try {
            scanner.startScan(null, settings, scanCallback);
        } catch (Exception e) {
            scanner.startScan(scanCallback);
        }

        handler.postDelayed(bondedFallbackTask, 5000);
        handler.postDelayed(scanTimeoutTask, 14000);
    }

    private void tryBondedFallback() {
        if (!scanning) return;
        BluetoothManager bm = (BluetoothManager) activity.getSystemService(Context.BLUETOOTH_SERVICE);
        BluetoothAdapter adapter = bm != null ? bm.getAdapter() : null;
        if (adapter == null) return;
        try {
            for (BluetoothDevice bonded : adapter.getBondedDevices()) {
                String name = bonded.getName();
                if (name != null && name.toLowerCase().startsWith("study")) {
                    stopScan();
                    connectAttempts = 0;
                    connectDevice(bonded, name, true);
                    return;
                }
            }
        } catch (Exception ignored) {}
    }

    private void onScanTimeout() {
        if (scanning) {
            stopScan();
            callback.onState("error", "StudyMonitor BLE not found nearby. Keep ESP32 powered ON.");
        }
    }

    private void stopScan() {
        if (!scanning) return;
        scanning = false;
        handler.removeCallbacks(bondedFallbackTask);
        handler.removeCallbacks(scanTimeoutTask);
        try {
            if (scanner != null) scanner.stopScan(scanCallback);
        } catch (Exception ignored) {}
    }

    private String extractName(BluetoothDevice dev, ScanRecord record) {
        String n = dev != null ? dev.getName() : null;
        if (n != null && !n.trim().isEmpty()) return n.trim();
        String recName = record != null ? record.getDeviceName() : null;
        if (recName != null && !recName.trim().isEmpty()) return recName.trim();
        return "StudyMonitor";
    }

    private void handleDiscoveredResult(ScanResult result) {
        if (!scanning || result == null || result.getDevice() == null) return;
        BluetoothDevice dev = result.getDevice();
        ScanRecord rec = result.getScanRecord();
        String devName = dev.getName();
        String recName = rec != null ? rec.getDeviceName() : null;
        boolean nameMatch = (devName != null && devName.toLowerCase().startsWith("study"))
                || (recName != null && recName.toLowerCase().startsWith("study"));
        boolean uuidMatch = rec != null
                && rec.getServiceUuids() != null
                && rec.getServiceUuids().contains(new ParcelUuid(SERVICE_UUID));
        if (nameMatch || uuidMatch) {
            stopScan();
            connectAttempts = 0;
            connectDevice(dev, extractName(dev, rec), false);
        }
    }

    private final ScanCallback scanCallback = new ScanCallback() {
        @Override
        public void onScanResult(int callbackType, ScanResult result) {
            handler.post(() -> handleDiscoveredResult(result));
        }

        @Override
        public void onBatchScanResults(List<ScanResult> results) {
            handler.post(() -> {
                if (results == null) return;
                for (ScanResult r : results) {
                    if (!scanning) break;
                    handleDiscoveredResult(r);
                }
            });
        }

        @Override
        public void onScanFailed(int errorCode) {
            handler.post(() -> {
                stopScan();
                callback.onState("error", "BLE scan failed (code " + errorCode + ")");
            });
        }
    };

    private void connectDevice(BluetoothDevice device, String displayName, boolean forceRefresh) {
        if (device == null) return;
        cancelPendingConnectRunnables();
        closeGattOnly();

        targetDevice = device;
        targetDeviceName = (displayName != null && !displayName.isEmpty()) ? displayName : "StudyMonitor";
        connectAttempts++;
        servicesStarted = false;
        servicesReady = false;

        callback.onState("connecting", "Connecting GATT to " + targetDeviceName
                + (connectAttempts > 1 ? " (attempt " + connectAttempts + "/" + MAX_CONNECT_ATTEMPTS + ")..." : "..."));

        // Wait 180ms after stopping LE scan so Android BT stack avoids GATT 133 collision.
        pendingConnectRunnable = () -> {
            if (userDisconnected || targetDevice == null) return;
            BluetoothGatt gatt = targetDevice.connectGatt(
                    activity, false, gattCallback, BluetoothDevice.TRANSPORT_LE);
            if (gatt == null) {
                scheduleRetryOrFail("connectGatt returned null");
                return;
            }
            bluetoothGatt = gatt;
            if (forceRefresh) {
                refreshGattCache(gatt);
            }
        };
        handler.postDelayed(pendingConnectRunnable, 180);
    }

    private void scheduleRetryOrFail(String reason) {
        closeGattOnly();
        connected = false;
        cmdChar = null;
        gattQueue.clear();
        gattBusy = false;

        if (!userDisconnected && !servicesReady && connectAttempts < MAX_CONNECT_ATTEMPTS && targetDevice != null) {
            BluetoothDevice retryDev = targetDevice;
            String retryName = targetDeviceName;
            callback.onState("connecting", "Retrying Bluetooth link (" + (connectAttempts + 1) + "/" + MAX_CONNECT_ATTEMPTS + ")...");
            retryConnectRunnable = () -> connectDevice(retryDev, retryName, true);
            handler.postDelayed(retryConnectRunnable, 350);
        } else {
            callback.onState("error", reason != null ? reason : "StudyMonitor BLE connection failed");
        }
    }

    private void refreshGattCache(BluetoothGatt gatt) {
        if (gatt == null) return;
        try {
            Method refresh = gatt.getClass().getMethod("refresh");
            refresh.invoke(gatt);
        } catch (Exception ignored) {}
    }

    private void cancelPendingConnectRunnables() {
        if (pendingConnectRunnable != null) {
            handler.removeCallbacks(pendingConnectRunnable);
            pendingConnectRunnable = null;
        }
        if (retryConnectRunnable != null) {
            handler.removeCallbacks(retryConnectRunnable);
            retryConnectRunnable = null;
        }
        handler.removeCallbacks(mtuFallbackTask);
        handler.removeCallbacks(opTimeoutTask);
    }

    private void closeGattOnly() {
        BluetoothGatt old = bluetoothGatt;
        bluetoothGatt = null;
        if (old != null) {
            try { old.disconnect(); } catch (Exception ignored) {}
            try { old.close(); } catch (Exception ignored) {}
        }
    }

    private void disconnectInternal(boolean emitEvent) {
        disconnectInternal(emitEvent, "Disconnected");
    }

    private void disconnectInternal(boolean emitEvent, String detail) {
        stopScan();
        cancelPendingConnectRunnables();
        connected = false;
        servicesStarted = false;
        servicesReady = false;
        cmdChar = null;
        targetDevice = null;
        gattQueue.clear();
        gattBusy = false;
        closeGattOnly();
        if (emitEvent) callback.onState("disconnected", detail != null ? detail : "Disconnected");
    }

    private void enqueueOp(Runnable op) {
        gattQueue.add(op);
        if (!gattBusy) runNextOp();
    }

    private void runNextOp() {
        handler.removeCallbacks(opTimeoutTask);
        if (gattQueue.isEmpty()) {
            gattBusy = false;
            return;
        }
        gattBusy = true;
        Runnable next = gattQueue.poll();
        if (next != null) {
            handler.postDelayed(opTimeoutTask, 2500);
            try {
                next.run();
            } catch (Exception e) {
                finishOp();
            }
        }
    }

    private void finishOp() {
        handler.removeCallbacks(opTimeoutTask);
        handler.post(this::runNextOp);
    }

    private void enableNotify(BluetoothGatt gatt, BluetoothGattCharacteristic ch) {
        if (ch == null) return;
        enqueueOp(() -> {
            if (gatt != bluetoothGatt) {
                finishOp();
                return;
            }
            gatt.setCharacteristicNotification(ch, true);
            BluetoothGattDescriptor desc = ch.getDescriptor(CCCD_UUID);
            if (desc == null) {
                finishOp();
                return;
            }
            byte[] enable = BluetoothGattDescriptor.ENABLE_NOTIFICATION_VALUE;
            if (Build.VERSION.SDK_INT >= 33) {
                if (gatt.writeDescriptor(desc, enable) != 0) finishOp();
            } else {
                desc.setValue(enable);
                if (!gatt.writeDescriptor(desc)) finishOp();
            }
        });
    }

    private void readChar(BluetoothGatt gatt, BluetoothGattCharacteristic ch) {
        if (ch == null) return;
        enqueueOp(() -> {
            if (gatt != bluetoothGatt || !gatt.readCharacteristic(ch)) finishOp();
        });
    }

    private void dispatchValue(UUID uuid, byte[] value) {
        if (uuid == null || value == null) return;
        String text = new String(value, StandardCharsets.UTF_8);
        if (STATUS_UUID.equals(uuid)) {
            callback.onStatusPayload(text);
        } else if (PROFILES_UUID.equals(uuid)) {
            callback.onProfilesPayload(text);
        }
    }

    private void triggerDiscoveryIfNeeded() {
        BluetoothGatt gatt = bluetoothGatt;
        if (gatt == null || servicesStarted) return;
        servicesStarted = true;
        if (!gatt.discoverServices()) {
            scheduleRetryOrFail("Could not start GATT service discovery");
        }
    }

    private final BluetoothGattCallback gattCallback = new BluetoothGattCallback() {
        @Override
        public void onConnectionStateChange(BluetoothGatt gatt, int status, int newState) {
            handler.post(() -> {
                if (gatt != bluetoothGatt) return;
                if (newState == BluetoothProfile.STATE_CONNECTED && status == BluetoothGatt.GATT_SUCCESS) {
                    handler.postDelayed(() -> {
                        if (gatt != bluetoothGatt) return;
                        boolean mtuStarted = false;
                        try {
                            mtuStarted = gatt.requestMtu(512);
                        } catch (Exception ignored) {}
                        if (mtuStarted) {
                            handler.postDelayed(mtuFallbackTask, 1200);
                        } else {
                            triggerDiscoveryIfNeeded();
                        }
                    }, 160);
                } else if (newState == BluetoothProfile.STATE_DISCONNECTED || status != BluetoothGatt.GATT_SUCCESS) {
                    if (!servicesReady) {
                        scheduleRetryOrFail("Bluetooth GATT handshake failed (status " + status + ")");
                    } else {
                        disconnectInternal(true, isBluetoothEnabled() ? "StudyMonitor disconnected" : "Bluetooth turned off");
                    }
                }
            });
        }

        @Override
        public void onMtuChanged(BluetoothGatt gatt, int mtu, int status) {
            handler.post(() -> {
                if (gatt != bluetoothGatt) return;
                handler.removeCallbacks(mtuFallbackTask);
                triggerDiscoveryIfNeeded();
            });
        }

        @Override
        public void onServicesDiscovered(BluetoothGatt gatt, int status) {
            handler.post(() -> {
                if (gatt != bluetoothGatt) return;
                if (status != BluetoothGatt.GATT_SUCCESS) {
                    scheduleRetryOrFail("GATT service discovery failed (status " + status + ")");
                    return;
                }
                BluetoothGattService svc = gatt.getService(SERVICE_UUID);
                if (svc == null) {
                    refreshGattCache(gatt);
                    scheduleRetryOrFail("StudyMonitor BLE service missing");
                    return;
                }
                BluetoothGattCharacteristic statusCh = svc.getCharacteristic(STATUS_UUID);
                BluetoothGattCharacteristic profilesCh = svc.getCharacteristic(PROFILES_UUID);
                cmdChar = svc.getCharacteristic(CMD_UUID);
                if (statusCh == null || cmdChar == null) {
                    scheduleRetryOrFail("StudyMonitor BLE characteristics incomplete");
                    return;
                }
                servicesReady = true;
                connected = true;
                String devName = extractName(gatt.getDevice(), null);
                callback.onState("connected", devName);

                enableNotify(gatt, profilesCh);
                enableNotify(gatt, statusCh);
                readChar(gatt, profilesCh);
                readChar(gatt, statusCh);
                write("REQ_SYNC");
            });
        }

        @Override
        public void onDescriptorWrite(BluetoothGatt gatt, BluetoothGattDescriptor d, int status) {
            finishOp();
        }

        @Override
        public void onCharacteristicWrite(BluetoothGatt gatt, BluetoothGattCharacteristic c, int status) {
            finishOp();
        }

        @Override
        @SuppressWarnings("deprecation")
        public void onCharacteristicRead(BluetoothGatt gatt, BluetoothGattCharacteristic c, int status) {
            if (gatt == bluetoothGatt && status == BluetoothGatt.GATT_SUCCESS) {
                dispatchValue(c.getUuid(), c.getValue());
            }
            finishOp();
        }

        @Override
        public void onCharacteristicRead(BluetoothGatt gatt, BluetoothGattCharacteristic c, byte[] value, int status) {
            if (gatt == bluetoothGatt && status == BluetoothGatt.GATT_SUCCESS) {
                dispatchValue(c.getUuid(), value);
            }
            finishOp();
        }

        @Override
        @SuppressWarnings("deprecation")
        public void onCharacteristicChanged(BluetoothGatt gatt, BluetoothGattCharacteristic c) {
            if (gatt == bluetoothGatt) dispatchValue(c.getUuid(), c.getValue());
        }

        @Override
        public void onCharacteristicChanged(BluetoothGatt gatt, BluetoothGattCharacteristic c, byte[] value) {
            if (gatt == bluetoothGatt) dispatchValue(c.getUuid(), value);
        }
    };
}
