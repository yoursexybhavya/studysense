import SwiftUI

struct ContentView: View {
    var body: some View {
        ZStack {
            Color(red: 250 / 255, green: 248 / 255, blue: 243 / 255)
                .ignoresSafeArea()
            WebView()
                .ignoresSafeArea(.keyboard)
        }
        .preferredColorScheme(.light)
    }
}
