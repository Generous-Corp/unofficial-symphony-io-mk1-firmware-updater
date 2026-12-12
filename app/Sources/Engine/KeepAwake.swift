import Foundation

/// SPEC D17: the Mac is kept from idle sleep while a flow runs. A closed lid or a forced sleep
/// is not prevented by any assertion. The app's implementation is PowerAssertionKeepAwake
/// (Sources/App); the tests use a recording one.
public protocol KeepAwake: AnyObject {
    /// Returns nil on success, otherwise the reason. Called on the engine's thread.
    func hold(_ on: Bool) -> String?
}
