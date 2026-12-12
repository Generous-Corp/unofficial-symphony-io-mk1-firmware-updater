import Foundation

// The Terms of Use (TERMS.md at the repository root, bundled as Contents/Resources/TERMS.md by
// build.sh; there is no second copy). The user agrees once per version before the updater does
// anything with a unit or the Maestro USB helper. The version is the text of the
// "Effective date:" line, so a new date asks again.

public struct Terms: Equatable, Sendable {
    public let text: String
    public let version: String

    /// nil when the text has no "Effective date:" line (build.sh refuses such a file).
    public init?(text: String) {
        guard let version = Terms.version(of: text) else { return nil }
        self.text = text
        self.version = version
    }

    public static func version(of text: String) -> String? {
        for line in text.split(whereSeparator: \.isNewline) {
            let trimmed = line.trimmingCharacters(in: .whitespaces)
            if trimmed.hasPrefix("Effective date:") {
                let value = trimmed.dropFirst("Effective date:".count).trimmingCharacters(in: .whitespaces)
                return value.isEmpty ? nil : value
            }
        }
        return nil
    }
}

/// The remembered agreement: the version the user agreed to, in the settings store
/// (UserDefaults in the app).
public final class TermsAgreement {
    public static let key = "AgreedTermsVersion"
    public let terms: Terms
    private let store: SettingsStore

    public init(terms: Terms, store: SettingsStore) {
        self.terms = terms
        self.store = store
    }

    /// The version agreed to earlier, if any.
    public var agreedVersion: String? { store.string(forKey: TermsAgreement.key) }
    public var agreed: Bool { agreedVersion == terms.version }
    public func record() { store.setString(terms.version, forKey: TermsAgreement.key) }
}
