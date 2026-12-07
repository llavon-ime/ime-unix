import Foundation

// Platform-independent key translation. The macOS adapter converts an NSEvent
// into these primitives; tests drive them directly.
struct KeyModifiers {
    var shift = false
    var capsLock = false
    var control = false
    var option = false
    var command = false

    // Ctrl/Alt/Cmd: Shift combined with one of these is a shortcut, not text.
    var hasCommandModifier: Bool { control || option || command }
}

enum KeyTranslation {
    // X11 keysyms for the physical keys the engine interprets.
    static func symbol(keyCode: UInt16, charactersIgnoringModifiers: String?) -> UInt32 {
        switch keyCode {
        case 0x24: return 0xff0d // Return
        case 0x4c: return 0xff8d // Keypad Enter
        case 0x30: return 0xff09 // Tab
        case 0x31: return 0x20 // Space
        case 0x33: return 0xff08 // Delete (backspace)
        case 0x75: return 0xffff // Forward delete
        case 0x35: return 0xff1b // Escape
        case 0x39: return 0xffe5 // Caps Lock
        case 0x38: return 0xffe1 // Left Shift
        case 0x3c: return 0xffe2 // Right Shift
        case 0x47: return 0xff0b // Clear
        case 0x72: return 0xff6a // Help
        case 0x73: return 0xff50 // Home
        case 0x77: return 0xff57 // End
        case 0x74: return 0xff55 // Page Up
        case 0x79: return 0xff56 // Page Down
        case 0x7b: return 0xff51 // Left
        case 0x7c: return 0xff53 // Right
        case 0x7d: return 0xff54 // Down
        case 0x7e: return 0xff52 // Up
        // Keypad
        case 0x41: return 0xffae // KP_Decimal
        case 0x43: return 0xffaa // KP_Multiply
        case 0x45: return 0xffab // KP_Add
        case 0x4b: return 0xffaf // KP_Divide
        case 0x4e: return 0xffad // KP_Subtract
        case 0x51: return 0xffbd // KP_Equal
        case 0x52: return 0xffb0 // KP_0
        case 0x53: return 0xffb1 // KP_1
        case 0x54: return 0xffb2 // KP_2
        case 0x55: return 0xffb3 // KP_3
        case 0x56: return 0xffb4 // KP_4
        case 0x57: return 0xffb5 // KP_5
        case 0x58: return 0xffb6 // KP_6
        case 0x59: return 0xffb7 // KP_7
        case 0x5b: return 0xffb8 // KP_8
        case 0x5c: return 0xffb9 // KP_9
        default: break
        }
        guard let scalar = charactersIgnoringModifiers?.unicodeScalars.first else { return 0 }
        return scalar.value
    }

    // AppKit's Shift flag is shared by both keys. Its device-dependent
    // flags identify which key went up when the other one is still held.
    static func modifierIsRelease(keyCode: UInt16, flags: UInt, shift: Bool) -> Bool {
        let leftShift: UInt = 0x02
        let rightShift: UInt = 0x04
        let itsFlag: UInt
        switch keyCode {
        case 0x38: itsFlag = leftShift
        case 0x3c: itsFlag = rightShift
        default: return true
        }
        if flags & (leftShift | rightShift) == 0 { return !shift }
        return flags & itsFlag == 0
    }

    // X11 modifier bits, matching the engine's InputKeyState.
    static func states(_ modifiers: KeyModifiers) -> UInt32 {
        var states: UInt32 = 0
        if modifiers.shift { states |= 1 << 0 } // Shift
        if modifiers.capsLock { states |= 1 << 1 } // CapsLock
        if modifiers.control { states |= 1 << 2 } // Control
        if modifiers.option { states |= 1 << 3 } // Mod1 / Alt
        if modifiers.command { states |= 1 << 6 } // Super
        return states
    }

    // The engine's normalize_key() folds Shift into the keysym, so the adapter
    // only has to resolve CapsLock, which the engine cannot see in the keysym:
    // X11 lets Shift and CapsLock cancel each other, and AppKit's
    // charactersIgnoringModifiers never applies CapsLock. Everything else is
    // left untouched so every frontend hands the engine the same key state.
    static func normalized(sym: UInt32, modifiers: KeyModifiers) -> (sym: UInt32, modifiers: KeyModifiers) {
        var sym = sym
        var modifiers = modifiers
        if let letter = asciiLetter(sym) {
            sym = modifiers.shift != modifiers.capsLock ? upper(letter) : lower(letter)
            if !modifiers.hasCommandModifier { modifiers.shift = false }
        }
        return (sym, modifiers)
    }

    private static func asciiLetter(_ value: UInt32) -> UInt32? {
        let upper = value >= 0x41 && value <= 0x5a
        let lower = value >= 0x61 && value <= 0x7a
        return upper || lower ? value : nil
    }

    private static func upper(_ value: UInt32) -> UInt32 {
        value >= 0x61 && value <= 0x7a ? value - 0x20 : value
    }

    private static func lower(_ value: UInt32) -> UInt32 {
        value >= 0x41 && value <= 0x5a ? value + 0x20 : value
    }
}
