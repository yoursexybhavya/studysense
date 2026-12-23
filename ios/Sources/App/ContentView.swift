import SwiftUI

struct ContentView: View {
    var body: some View {
        ZStack {
            Color(red: 14 / 255, green: 15 / 255, blue: 16 / 255)
                .ignoresSafeArea()
            WebView()
                .ignoresSafeArea(.keyboard)
        }
    }
}
