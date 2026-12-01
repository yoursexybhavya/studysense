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
import android.bluetooth.le.ScanResult;
import android.content.Context;
import android.content.Intent;
import android.content.pm.PackageManager;
import android.os.Build;
import android.os.Handler;
import android.os.Looper;
import android.os.ParcelUuid;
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
    private BluetoothGattCharacteristic cmdChar;
    private volatile boolean connected = false;
    private boolean scanning = false;
    private boolean pendingConnect = false;
    private boolean gattBusy = false;
    private final Runnable bondedFallbackTask = this::tryBondedFallback;
    private final Runnable scanTimeoutTask = this::onScanTimeout;

    StudySenseBleClient(Activity activity, Callback callback) {
        this.activity = activity;
        this.callback = callback;
    }

    boolean isConnected() {
        return connected;
    }

    void connect() {
        handler.post(() -> {
            if (!ensurePermissions()) {
                pendingConnect = true;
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
            disconnectInternal(false);
            startScan(adapter);
        });
    }

    void write(String payload) {
        if (payload == null) return;
        handler.post(() -> {
            if (!connected || bluetoothGatt == null || cmdChar == null) return;
            byte[] bytes = payload.getBytes(StandardCharsets.UTF_8);
            enqueueOp(() -> {
                if (Build.VERSION.SDK_INT >= 33) {
                    int rc = bluetoothGatt.writeCharacteristic(cmdChar, bytes, BluetoothGattCharacteristic.WRITE_TYPE_DEFAULT);
                    if (rc != 0) finishOp();
                } else {
                    cmdChar.setWriteType(BluetoothGattCharacteristic.WRITE_TYPE_DEFAULT);
                    cmdChar.setValue(bytes);
                    if (!bluetoothGatt.writeCharacteristic(cmdChar)) finishOp();
                }
            });
        });
    }

    void disconnect() {
        handler.post(() -> disconnectInternal(true));
    }

    void handlePermissionsResult(int requestCode) {
        if (requestCode == REQ_BLE_PERMS && pendingConnect) {
            pendingConnect = false;
            if (hasPermissions()) {
                connect();
            } else {
                callback.onState("error", "Bluetooth & Location permissions are required to scan StudyMonitor");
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

    private boolean hasPermissions() {
        List<String> needed = requiredPermissions();
        for (String p : needed) {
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
        scanner.startScan(scanCallback);

        handler.postDelayed(bondedFallbackTask, 3500);
        handler.postDelayed(scanTimeoutTask, 12000);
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
                    connectDevice(bonded);
                    return;
                }
            }
        } catch (Exception ignored) {}
    }

    private void onScanTimeout() {
        if (scanning) {
            stopScan();
            callback.onState("error", "StudyMonitor BLE not found nearby");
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

    private final ScanCallback scanCallback = new ScanCallback() {
        @Override
        public void onScanResult(int callbackType, ScanResult result) {
            if (!scanning || result == null || result.getDevice() == null) return;
            BluetoothDevice dev = result.getDevice();
            String name = dev.getName();
            boolean nameMatch = name != null && name.toLowerCase().startsWith("study");
            boolean uuidMatch = result.getScanRecord() != null
                    && result.getScanRecord().getServiceUuids() != null
                    && result.getScanRecord().getServiceUuids().contains(new ParcelUuid(SERVICE_UUID));
            if (nameMatch || uuidMatch) {
                stopScan();
                connectDevice(dev);
            }
        }

        @Override
        public void onScanFailed(int errorCode) {
            stopScan();
            callback.onState("error", "BLE scan failed (" + errorCode + ")");
        }
    };

    private void connectDevice(BluetoothDevice device) {
        String name = device.getName() != null ? device.getName() : "StudyMonitor";
        callback.onState("connecting", "Connecting GATT to " + name + "...");
        bluetoothGatt = device.connectGatt(activity, false, gattCallback, BluetoothDevice.TRANSPORT_LE);
    }

    private void disconnectInternal(boolean emitEvent) {
        stopScan();
        connected = false;
        cmdChar = null;
        gattQueue.clear();
        gattBusy = false;
        if (bluetoothGatt != null) {
            try { bluetoothGatt.disconnect(); } catch (Exception ignored) {}
            try { bluetoothGatt.close(); } catch (Exception ignored) {}
            bluetoothGatt = null;
        }
        if (emitEvent) callback.onState("disconnected", "Disconnected");
    }

    private void enqueueOp(Runnable op) {
        gattQueue.add(op);
        if (!gattBusy) runNextOp();
    }

    private void runNextOp() {
        if (gattQueue.isEmpty()) {
            gattBusy = false;
            return;
        }
        gattBusy = true;
        Runnable next = gattQueue.poll();
        if (next != null) {
            try {
                next.run();
            } catch (Exception e) {
                finishOp();
            }
        }
    }

    private void finishOp() {
        handler.post(this::runNextOp);
    }

    private void enableNotify(BluetoothGatt gatt, BluetoothGattCharacteristic ch) {
        if (ch == null) return;
        enqueueOp(() -> {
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
            if (!gatt.readCharacteristic(ch)) finishOp();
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

    private final BluetoothGattCallback gattCallback = new BluetoothGattCallback() {
        @Override
        public void onConnectionStateChange(BluetoothGatt gatt, int status, int newState) {
            if (newState == BluetoothProfile.STATE_CONNECTED && status == BluetoothGatt.GATT_SUCCESS) {
                handler.post(() -> {
                    if (!gatt.requestMtu(512)) {
                        gatt.discoverServices();
                    }
                });
            } else if (newState == BluetoothProfile.STATE_DISCONNECTED) {
                handler.post(() -> disconnectInternal(true));
            }
        }

        @Override
        public void onMtuChanged(BluetoothGatt gatt, int mtu, int status) {
            handler.post(gatt::discoverServices);
        }

        @Override
        public void onServicesDiscovered(BluetoothGatt gatt, int status) {
            handler.post(() -> {
                if (status != BluetoothGatt.GATT_SUCCESS) {
                    disconnectInternal(false);
                    callback.onState("error", "GATT service discovery failed");
                    return;
                }
                BluetoothGattService svc = gatt.getService(SERVICE_UUID);
                if (svc == null) {
                    disconnectInternal(false);
                    callback.onState("error", "StudyMonitor BLE service missing");
                    return;
                }
                BluetoothGattCharacteristic statusCh = svc.getCharacteristic(STATUS_UUID);
                BluetoothGattCharacteristic profilesCh = svc.getCharacteristic(PROFILES_UUID);
                cmdChar = svc.getCharacteristic(CMD_UUID);
                if (statusCh == null || cmdChar == null) {
                    disconnectInternal(false);
                    callback.onState("error", "StudyMonitor BLE characteristics incomplete");
                    return;
                }
                connected = true;
                String devName = gatt.getDevice() != null && gatt.getDevice().getName() != null
                        ? gatt.getDevice().getName() : "StudyMonitor";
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
            if (status == BluetoothGatt.GATT_SUCCESS) dispatchValue(c.getUuid(), c.getValue());
            finishOp();
        }

        @Override
        public void onCharacteristicRead(BluetoothGatt gatt, BluetoothGattCharacteristic c, byte[] value, int status) {
            if (status == BluetoothGatt.GATT_SUCCESS) dispatchValue(c.getUuid(), value);
            finishOp();
        }

        @Override
        @SuppressWarnings("deprecation")
        public void onCharacteristicChanged(BluetoothGatt gatt, BluetoothGattCharacteristic c) {
            dispatchValue(c.getUuid(), c.getValue());
        }

        @Override
        public void onCharacteristicChanged(BluetoothGatt gatt, BluetoothGattCharacteristic c, byte[] value) {
            dispatchValue(c.getUuid(), value);
        }
    };
}
