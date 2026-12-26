@preconcurrency import CoreBluetooth
import Foundation
@preconcurrency import WebKit

@MainActor
final class BLEBridge: NSObject, CBCentralManagerDelegate, CBPeripheralDelegate {
    private let serviceUUID = CBUUID(string: "4fafc201-1fb5-459e-8fcc-c5c9c331914b")
    private let statusUUID = CBUUID(string: "beb5483e-36e1-4688-b7f5-ea07361b26a8")
    private let cmdUUID = CBUUID(string: "82896244-0853-4e43-996c-850c5a6c7b21")
    private let profilesUUID = CBUUID(string: "f3b6a910-4c72-4d38-b5e1-98a42c1d0f3a")

    weak var webView: WKWebView?

    private var central: CBCentralManager?
    private var peripheral: CBPeripheral?
    private var statusChar: CBCharacteristic?
    private var cmdChar: CBCharacteristic?
    private var profilesChar: CBCharacteristic?
    private var wantsConnect = false
    private var isScanning = false
    private var isSessionConnected = false
    private var scanTimer: Timer?
    private var linkTimer: Timer?

    func handleJSMessage(_ body: Any) {
        guard let dict = body as? [String: Any],
              let action = dict["action"] as? String else { return }
        switch action {
        case "connect":
            connect()
        case "disconnect":
            disconnect()
        case "write":
            if let payload = dict["payload"] as? String {
                write(payload)
            }
        default:
            break
        }
    }

    func connect() {
        wantsConnect = true
        if central == nil {
            central = CBCentralManager(delegate: self, queue: .main)
            emitState("scanning", detail: "Starting iOS Bluetooth...")
            return
        }
        guard let central else { return }
        evaluateCentralStateAndScan(central)
    }

    func disconnect() {
        wantsConnect = false
        stopScan()
        if let p = peripheral, let central, central.state == .poweredOn {
            central.cancelPeripheralConnection(p)
        }
        clearPeripheralState()
        emitState("disconnected", detail: "Disconnected")
    }

    func write(_ payload: String) {
        guard let central, central.state == .poweredOn else {
            if isSessionConnected || peripheral != nil {
                handleForcedDisconnect(detail: "Bluetooth turned off")
            }
            return
        }
        guard let peripheral, peripheral.state == .connected, let cmdChar,
              let data = payload.data(using: .utf8) else {
            if isSessionConnected && peripheral?.state != .connected {
                handleForcedDisconnect(detail: "StudyMonitor disconnected")
            }
            return
        }
        let writeType: CBCharacteristicWriteType = cmdChar.properties.contains(.write) ? .withResponse : .withoutResponse
        peripheral.writeValue(data, for: cmdChar, type: writeType)
    }

    private func handleForcedDisconnect(detail: String) {
        let shouldEmit = isSessionConnected || peripheral != nil
        wantsConnect = false
        stopScan()
        if let p = peripheral, let central, central.state == .poweredOn {
            central.cancelPeripheralConnection(p)
        }
        clearPeripheralState()
        if shouldEmit {
            emitState("disconnected", detail: detail)
        }
    }

    private func startLinkWatchdog() {
        linkTimer?.invalidate()
        linkTimer = Timer.scheduledTimer(withTimeInterval: 2.0, repeats: true) { [weak self] _ in
            Task { @MainActor in
                guard let self else { return }
                guard self.isSessionConnected else {
                    self.linkTimer?.invalidate()
                    self.linkTimer = nil
                    return
                }
                guard let central = self.central, central.state == .poweredOn else {
                    self.handleForcedDisconnect(detail: "Bluetooth turned off")
                    return
                }
                if self.peripheral?.state != .connected {
                    self.handleForcedDisconnect(detail: "StudyMonitor disconnected")
                }
            }
        }
    }

    private func evaluateCentralStateAndScan(_ central: CBCentralManager) {
        switch central.state {
        case .poweredOn:
            startScan(central)
        case .poweredOff:
            emitState("error", detail: "Turn ON Bluetooth in iPhone Settings or Control Center")
        case .unauthorized:
            emitState("error", detail: "Allow Bluetooth access for StudySense in iPhone Settings")
        case .unsupported:
            emitState("error", detail: "Bluetooth Low Energy unsupported on this device")
        default:
            emitState("scanning", detail: "Waiting for iOS Bluetooth...")
        }
    }

    private func startScan(_ central: CBCentralManager) {
        if let existing = central.retrieveConnectedPeripherals(withServices: [serviceUUID]).first {
            wantsConnect = false
            connectPeripheral(existing, via: central)
            return
        }

        if let prev = peripheral {
            central.cancelPeripheralConnection(prev)
            clearPeripheralState()
        }

        stopScan()
        isScanning = true
        emitState("scanning", detail: "Scanning via iOS CoreBluetooth for StudyMonitor...")
        central.scanForPeripherals(withServices: nil, options: [CBCentralManagerScanOptionAllowDuplicatesKey: false])

        scanTimer = Timer.scheduledTimer(withTimeInterval: 12.0, repeats: false) { [weak self] _ in
            Task { @MainActor in
                guard let self, self.isScanning else { return }
                self.stopScan()
                self.wantsConnect = false
                self.emitState("error", detail: "StudyMonitor BLE not found nearby")
            }
        }
    }

    private func stopScan() {
        scanTimer?.invalidate()
        scanTimer = nil
        if isScanning {
            central?.stopScan()
            isScanning = false
        }
    }

    private func connectPeripheral(_ p: CBPeripheral, via central: CBCentralManager) {
        peripheral = p
        p.delegate = self
        emitState("connecting", detail: "Connecting to \(p.name ?? "StudyMonitor")...")
        central.connect(p, options: nil)
    }

    private func clearPeripheralState() {
        linkTimer?.invalidate()
        linkTimer = nil
        isSessionConnected = false
        peripheral?.delegate = nil
        peripheral = nil
        statusChar = nil
        cmdChar = nil
        profilesChar = nil
        dispatchJS("if(window.StudySenseNativeBLE)window.StudySenseNativeBLE.connected=false;")
    }

    private func emitState(_ state: String, detail: String) {
        let isConn = (state == "connected")
        dispatchJS(
            "if(window.StudySenseNativeBLE)window.StudySenseNativeBLE.connected=\(isConn ? "true" : "false");" +
            "if(window._onNativeBleState)window._onNativeBleState(\(jsQuote(state)),\(jsQuote(detail)));"
        )
    }

    private func dispatchJS(_ script: String) {
        webView?.evaluateJavaScript(script, completionHandler: nil)
    }

    private func jsQuote(_ value: String) -> String {
        guard let data = try? JSONSerialization.data(withJSONObject: [value]),
              let raw = String(data: data, encoding: .utf8),
              raw.count >= 2 else {
            return "\"\""
        }
        return String(raw.dropFirst().dropLast())
    }

    // MARK: - CBCentralManagerDelegate
    nonisolated func centralManagerDidUpdateState(_ central: CBCentralManager) {
        MainActor.assumeIsolated {
            if central.state != .poweredOn {
                if self.isSessionConnected || self.peripheral != nil {
                    let detail = (central.state == .poweredOff)
                        ? "Bluetooth turned off"
                        : "Bluetooth unavailable"
                    self.handleForcedDisconnect(detail: detail)
                    return
                }
                if self.isScanning {
                    self.stopScan()
                    self.wantsConnect = false
                }
            }
            if self.wantsConnect {
                self.evaluateCentralStateAndScan(central)
            }
        }
    }

    nonisolated func centralManager(
        _ central: CBCentralManager,
        didDiscover peripheral: CBPeripheral,
        advertisementData: [String: Any],
        rssi RSSI: NSNumber
    ) {
        let advName = advertisementData[CBAdvertisementDataLocalNameKey] as? String
        let advUuidStrings = (advertisementData[CBAdvertisementDataServiceUUIDsKey] as? [CBUUID])?.map { $0.uuidString.lowercased() } ?? []
        MainActor.assumeIsolated {
            guard self.isScanning else { return }
            let candidateName = (peripheral.name ?? advName ?? "").lowercased()
            let targetUuidStr = self.serviceUUID.uuidString.lowercased()
            if candidateName.hasPrefix("study") || advUuidStrings.contains(targetUuidStr) {
                self.stopScan()
                self.wantsConnect = false
                self.connectPeripheral(peripheral, via: central)
            }
        }
    }

    nonisolated func centralManager(_ central: CBCentralManager, didConnect peripheral: CBPeripheral) {
        MainActor.assumeIsolated {
            peripheral.discoverServices([self.serviceUUID])
        }
    }

    nonisolated func centralManager(_ central: CBCentralManager, didFailToConnect peripheral: CBPeripheral, error: Error?) {
        MainActor.assumeIsolated {
            self.clearPeripheralState()
            self.emitState("error", detail: error?.localizedDescription ?? "Failed to connect to StudyMonitor")
        }
    }

    nonisolated func centralManager(_ central: CBCentralManager, didDisconnectPeripheral peripheral: CBPeripheral, error: Error?) {
        MainActor.assumeIsolated {
            let shouldEmit = self.isSessionConnected || self.peripheral != nil
            self.clearPeripheralState()
            if shouldEmit {
                self.emitState("disconnected", detail: "StudyMonitor disconnected")
            }
        }
    }

    // MARK: - CBPeripheralDelegate
    nonisolated func peripheral(_ peripheral: CBPeripheral, didDiscoverServices error: Error?) {
        MainActor.assumeIsolated {
            if let error {
                self.emitState("error", detail: error.localizedDescription)
                return
            }
            guard let svc = peripheral.services?.first(where: { $0.uuid == self.serviceUUID }) else {
                self.emitState("error", detail: "StudyMonitor service missing")
                return
            }
            peripheral.discoverCharacteristics([self.statusUUID, self.cmdUUID, self.profilesUUID], for: svc)
        }
    }

    nonisolated func peripheral(_ peripheral: CBPeripheral, didDiscoverCharacteristicsFor service: CBService, error: Error?) {
        MainActor.assumeIsolated {
            if let error {
                self.emitState("error", detail: error.localizedDescription)
                return
            }
            for ch in service.characteristics ?? [] {
                if ch.uuid == self.statusUUID {
                    self.statusChar = ch
                    peripheral.setNotifyValue(true, for: ch)
                    peripheral.readValue(for: ch)
                } else if ch.uuid == self.cmdUUID {
                    self.cmdChar = ch
                } else if ch.uuid == self.profilesUUID {
                    self.profilesChar = ch
                    peripheral.setNotifyValue(true, for: ch)
                    peripheral.readValue(for: ch)
                }
            }
            self.isSessionConnected = true
            self.startLinkWatchdog()
            self.emitState("connected", detail: peripheral.name ?? "StudyMonitor")
            DispatchQueue.main.asyncAfter(deadline: .now() + 0.35) { [weak self] in
                self?.write("REQ_SYNC")
            }
        }
    }

    nonisolated func peripheral(_ peripheral: CBPeripheral, didUpdateValueFor characteristic: CBCharacteristic, error: Error?) {
        MainActor.assumeIsolated {
            guard error == nil, let data = characteristic.value,
                  let text = String(data: data, encoding: .utf8) else { return }
            if characteristic.uuid == self.statusUUID {
                self.dispatchJS("if(window._onNativeBleStatus)window._onNativeBleStatus(\(self.jsQuote(text)));")
            } else if characteristic.uuid == self.profilesUUID {
                self.dispatchJS("if(window._onNativeBleProfiles)window._onNativeBleProfiles(\(self.jsQuote(text)));")
            }
        }
    }
}
