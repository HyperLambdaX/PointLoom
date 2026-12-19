import AppKit
import PointLoomBridge

/// Translates key presses into the core's keys (SPEC 8.5, key recognition). Pure, so
/// it can be tested without NSEvent.
enum KeyTranslation {
    enum KeyCode {
        static let leftArrow: UInt16 = 123
        static let rightArrow: UInt16 = 124
        static let downArrow: UInt16 = 125
        static let upArrow: UInt16 = 126
        static let escape: UInt16 = 53
        static let keypadPlus: UInt16 = 69
        static let keypadMinus: UInt16 = 78
    }

    /// The core key for a press, or nil when the key is not one of ours.
    /// Arrows, Esc and the keypad go by key code; letters and digits by
    /// `charactersIgnoringModifiers`, so other keyboard layouts work.
    static func key(keyCode: UInt16, charactersIgnoringModifiers: String?) -> pointloom.Key? {
        switch keyCode {
        case KeyCode.upArrow: return .Up
        case KeyCode.downArrow: return .Down
        case KeyCode.leftArrow: return .Left
        case KeyCode.rightArrow: return .Right
        case KeyCode.escape: return .Escape
        case KeyCode.keypadPlus: return .Plus
        case KeyCode.keypadMinus: return .Minus
        default: break
        }
        switch charactersIgnoringModifiers?.lowercased() {
        case "f": return .F
        case "r": return .R
        case "h": return .H
        case "o": return .O
        case "p": return .P
        case "1": return .Digit1
        case "2": return .Digit2
        case "3": return .Digit3
        case "4": return .Digit4
        case "5": return .Digit5
        case "=", "+": return .Plus
        case "-": return .Minus
        default: return nil
        }
    }

    static func modifiers(_ flags: NSEvent.ModifierFlags) -> UInt32 {
        var bits: UInt32 = 0
        if flags.contains(.shift) { bits |= pointloom.Modifier.Shift.rawValue }
        if flags.contains(.option) { bits |= pointloom.Modifier.Alt.rawValue }
        if flags.contains(.command) { bits |= pointloom.Modifier.Primary.rawValue }
        return bits
    }

    /// ADR-017: Command + a letter or digit is a menu shortcut and never goes
    /// to the core; Control combinations belong to the system.
    static func shouldRoute(_ key: pointloom.Key, flags: NSEvent.ModifierFlags) -> Bool {
        if flags.contains(.control) { return false }
        switch key {
        case .Up, .Down, .Left, .Right, .Escape:
            return true
        default:
            return !flags.contains(.command)
        }
    }
}
