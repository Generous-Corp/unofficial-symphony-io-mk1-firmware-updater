import Foundation

/// The window's appearance: follow the system, or always light, or always dark.
public enum AppearanceChoice: String, CaseIterable, Equatable, Sendable {
    case automatic, light, dark

    public var menuTitle: String {
        switch self {
        case .automatic: return "Automatic"
        case .light: return "Light"
        case .dark: return "Dark"
        }
    }
}

/// Where the choice is kept between launches. The app uses UserDefaults.
public protocol SettingsStore: AnyObject {
    func string(forKey key: String) -> String?
    func setString(_ value: String, forKey key: String)
}

public final class UserDefaultsStore: SettingsStore {
    private let defaults: UserDefaults
    public init(_ defaults: UserDefaults = .standard) { self.defaults = defaults }
    public func string(forKey key: String) -> String? { defaults.string(forKey: key) }
    public func setString(_ value: String, forKey key: String) { defaults.set(value, forKey: key) }
}

/// Kept in memory only: for the tests and the snapshot mode, which must not touch the user's setting.
public final class MemorySettingsStore: SettingsStore {
    public private(set) var values: [String: String]
    public init(_ values: [String: String] = [:]) { self.values = values }
    public func string(forKey key: String) -> String? { values[key] }
    public func setString(_ value: String, forKey key: String) { values[key] = value }
}

/// The remembered appearance choice. Automatic until the user picks something else; a value
/// that is not one of the three choices counts as automatic.
public final class AppearanceSetting {
    public static let key = "appearance"

    private let store: SettingsStore
    /// Called with the choice at once when set, and again after every change, so that the
    /// window, the alerts and the About panel follow immediately.
    public var apply: ((AppearanceChoice) -> Void)? {
        didSet { apply?(choice) }
    }

    public init(store: SettingsStore) {
        self.store = store
        choice = store.string(forKey: AppearanceSetting.key).flatMap(AppearanceChoice.init(rawValue:)) ?? .automatic
    }

    public var choice: AppearanceChoice {
        didSet {
            guard choice != oldValue else { return }
            store.setString(choice.rawValue, forKey: AppearanceSetting.key)
            apply?(choice)
        }
    }
}
