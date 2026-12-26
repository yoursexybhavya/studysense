import SwiftUI
import UIKit
import WebKit

struct WebView: UIViewRepresentable {
    func makeCoordinator() -> Coordinator {
        Coordinator()
    }

    func makeUIView(context: Context) -> WKWebView {
        let configuration = WKWebViewConfiguration()
        configuration.allowsInlineMediaPlayback = true
        configuration.mediaTypesRequiringUserActionForPlayback = []

        // Enable universal local file access for local storage & HTTP calls
        configuration.preferences.setValue(true, forKey: "allowFileAccessFromFileURLs")
        configuration.setValue(true, forKey: "allowUniversalAccessFromFileURLs")

        // Bridge JS vibration & native CoreBluetooth BLE to iOS
        let contentController = WKUserContentController()
        contentController.add(context.coordinator, name: "haptic")
        contentController.add(context.coordinator, name: "bleBridge")

        let hapticBridgeScript = WKUserScript(
            source: """
            if (!window._hapticBridgeInstalled) {
                window._hapticBridgeInstalled = true;
                const originalVibrate = navigator.vibrate;
                navigator.vibrate = function(pattern) {
                    if (window.webkit && window.webkit.messageHandlers && window.webkit.messageHandlers.haptic) {
                        window.webkit.messageHandlers.haptic.postMessage({ pattern: pattern });
                    }
                    if (originalVibrate) originalVibrate.call(navigator, pattern);
                    return true;
                };
            }
            if (!window.StudySenseNativeBLE) {
                window.StudySenseNativeBLE = {
                    connected: false,
                    connect: function() {
                        window.webkit?.messageHandlers?.bleBridge?.postMessage({ action: 'connect' });
                    },
                    disconnect: function() {
                        window.webkit?.messageHandlers?.bleBridge?.postMessage({ action: 'disconnect' });
                    },
                    write: function(payload) {
                        window.webkit?.messageHandlers?.bleBridge?.postMessage({ action: 'write', payload: String(payload || '') });
                    }
                };
            }
            """,
            injectionTime: .atDocumentStart,
            forMainFrameOnly: false
        )
        contentController.addUserScript(hapticBridgeScript)
        configuration.userContentController = contentController

        let webView = WKWebView(frame: .zero, configuration: configuration)
        webView.uiDelegate = context.coordinator
        context.coordinator.bleBridge.webView = webView
        webView.backgroundColor = UIColor(red: 243 / 255, green: 240 / 255, blue: 232 / 255, alpha: 1)
        webView.isOpaque = false
        webView.scrollView.backgroundColor = UIColor(red: 243 / 255, green: 240 / 255, blue: 232 / 255, alpha: 1)
        webView.scrollView.bounces = false
        webView.scrollView.contentInsetAdjustmentBehavior = .never
        webView.customUserAgent = "StudySense-iOS/1.4.1 (iPhone; CPU iPhone OS 17_0 like Mac OS X)"

        // Strictly locate and load local bundled index.html
        let localUrl: URL? = Bundle.main.url(forResource: "index", withExtension: "html")
            ?? Bundle.main.url(forResource: "index", withExtension: "html", subdirectory: "www")

        if let url = localUrl {
            print("📱 StudySense: Loading local bundled app from \(url.path)")
            webView.loadFileURL(url, allowingReadAccessTo: url.deletingLastPathComponent())
        } else {
            let errorHtml = "<html><body style='background:#f3f0e8;color:#161615;display:flex;align-items:center;justify-content:center;height:100vh;font-family:-apple-system,sans-serif;'><h2>Error: index.html missing from bundle</h2></body></html>"
            webView.loadHTMLString(errorHtml, baseURL: nil)
        }

        return webView
    }

    func updateUIView(_ uiView: WKWebView, context: Context) {}

    class Coordinator: NSObject, WKScriptMessageHandler, WKUIDelegate {
        private let impactGenerator = UIImpactFeedbackGenerator(style: .medium)
        let bleBridge = BLEBridge()

        func userContentController(_ userContentController: WKUserContentController, didReceive message: WKScriptMessage) {
            if message.name == "bleBridge" {
                bleBridge.handleJSMessage(message.body)
                return
            }
            guard message.name == "haptic" else { return }
            impactGenerator.prepare()
            impactGenerator.impactOccurred()
        }

        private func topPresenter() -> UIViewController? {
            let scenes = UIApplication.shared.connectedScenes.compactMap { $0 as? UIWindowScene }
            let keyWindow = scenes.flatMap { $0.windows }.first { $0.isKeyWindow }
            var vc = keyWindow?.rootViewController
            while let presented = vc?.presentedViewController {
                vc = presented
            }
            return vc
        }

        func webView(
            _ webView: WKWebView,
            runJavaScriptAlertPanelWithMessage message: String,
            initiatedByFrame frame: WKFrameInfo,
            completionHandler: @escaping @MainActor () -> Void
        ) {
            guard let presenter = topPresenter() else {
                completionHandler()
                return
            }
            let alert = UIAlertController(title: "StudySense", message: message, preferredStyle: .alert)
            alert.addAction(UIAlertAction(title: "OK", style: .default) { _ in completionHandler() })
            presenter.present(alert, animated: true)
        }

        func webView(
            _ webView: WKWebView,
            runJavaScriptConfirmPanelWithMessage message: String,
            initiatedByFrame frame: WKFrameInfo,
            completionHandler: @escaping @MainActor (Bool) -> Void
        ) {
            guard let presenter = topPresenter() else {
                completionHandler(false)
                return
            }
            let alert = UIAlertController(title: "StudySense", message: message, preferredStyle: .alert)
            alert.addAction(UIAlertAction(title: "Cancel", style: .cancel) { _ in completionHandler(false) })
            alert.addAction(UIAlertAction(title: "OK", style: .default) { _ in completionHandler(true) })
            presenter.present(alert, animated: true)
        }

        func webView(
            _ webView: WKWebView,
            runJavaScriptTextInputPanelWithPrompt prompt: String,
            defaultText: String?,
            initiatedByFrame frame: WKFrameInfo,
            completionHandler: @escaping @MainActor (String?) -> Void
        ) {
            guard let presenter = topPresenter() else {
                completionHandler(nil)
                return
            }
            let alert = UIAlertController(title: "StudySense", message: prompt, preferredStyle: .alert)
            alert.addTextField { tf in tf.text = defaultText }
            alert.addAction(UIAlertAction(title: "Cancel", style: .cancel) { _ in completionHandler(nil) })
            alert.addAction(UIAlertAction(title: "OK", style: .default) { _ in
                completionHandler(alert.textFields?.first?.text)
            })
            presenter.present(alert, animated: true)
        }
    }
}
