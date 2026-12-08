#include "raw_key_harness.hpp"

#include <chrono>
#include <thread>

using namespace llavon::ime::rawkey;

// Shift+letter types English directly (DirectlyOutputUppercase, the default),
// mirroring McBopomofo: an empty buffer passes the key through, a non-empty
// buffer commits the composition (including unfinished readings) and the
// uppercase letter in a single commit.
RAWKEY_SUITE("shift letter uppercase", shift_letter_uppercase) {
    {
        Harness harness;
        harness.key(Key("A").with(kShift));
        RAWKEY_ASSERT(harness.preedit().empty());
    }
    {
        Harness harness;
        harness.type("su3");
        RAWKEY_ASSERT(harness.preedit() == "你");
        harness.expect_direct_commit("你A", Key("A").with(kShift));
        RAWKEY_ASSERT(harness.preedit().empty());
    }
    {
        Harness harness;
        // An unfinished reading is committed together with the letter.
        harness.type("gu");
        RAWKEY_ASSERT(harness.preedit() == "ㄕㄧ");
        harness.expect_direct_commit("ㄕㄧA", Key("A").with(kShift));
        RAWKEY_ASSERT(harness.preedit().empty());
    }
}

// ShiftLetterKeys=直接放入組字區 puts the letter into the composing buffer in
// any state, without committing anything.
RAWKEY_SUITE("shift letter buffer", shift_letter_lowercase_buffer) {
    {
        Harness harness;
        harness.set_config("ShiftLetterKeys", "直接放入組字區");
        harness.key(Key("A").with(kShift));
        RAWKEY_ASSERT(harness.preedit() == "a");
        harness.expect_commit("a");
    }
    {
        Harness harness;
        harness.set_config("ShiftLetterKeys", "直接放入組字區");
        harness.type("su3");
        harness.key(Key("A").with(kShift));
        RAWKEY_ASSERT(harness.preedit() == "你a");
        harness.expect_commit("你a");
    }
    {
        Harness harness;
        harness.set_config("ShiftLetterKeys", "直接放入組字區");
        harness.set_config("CapsLockInputsBopomofo", "True");
        // The frontends resolve Shift XOR CapsLock into the keysym case before
        // the engine sees the key, so CapsLock alone arrives as lowercase.
        harness.key(Key("a").with(kCapsLock));
        RAWKEY_ASSERT(harness.preedit() == "A");
        harness.expect_commit("A");
    }
}

// CapsLock handling follows McBopomofo: with CapsLockInputsBopomofo=True the
// letter case is inverted (CapsLock+letter stays Chinese,
// Shift+CapsLock+letter types English); with the default False everything
// passes through and the composition is reset.
RAWKEY_SUITE("shift letter caps lock", shift_letter_caps_lock) {
    {
        Harness harness;
        harness.set_config("CapsLockInputsBopomofo", "True");
        harness.key(Key("A").with(kCapsLock));
        RAWKEY_ASSERT(harness.preedit() == "ㄇ");
    }
    {
        Harness harness;
        harness.set_config("CapsLockInputsBopomofo", "True");
        harness.type("su3");
        // CapsLock+letter types English because the keysym stays lowercase.
        harness.expect_direct_commit("你A", Key("a").with(kCapsLock));
    }
    {
        Harness harness;
        harness.set_config("CapsLockInputsBopomofo", "False");
        harness.type("su3");
        RAWKEY_ASSERT(harness.preedit() == "你");
        // CapsLock on clears the composition and passes keys through.
        harness.key(Key("A").with(kCapsLock));
        RAWKEY_ASSERT(harness.preedit().empty());
    }
}

// The Hsu layout shares the same Shift behavior: tone keys only fire when
// lowercase, Shift+letter types English.
RAWKEY_SUITE("shift letter hsu", shift_letter_hsu) {
    {
        Harness harness;
        harness.set_config("BopomofoKeyboardLayout", "許氏");
        harness.type("hd");
        RAWKEY_ASSERT(harness.preedit() == "哦");
        harness.expect_direct_commit("哦D", Key("D").with(kShift));
    }
    {
        Harness harness;
        harness.set_config("BopomofoKeyboardLayout", "許氏");
        harness.key(Key("D").with(kShift));
        RAWKEY_ASSERT(harness.preedit().empty());
    }
}

// Shift+space commits the composition followed by a space; with an empty
// buffer it passes through.
RAWKEY_SUITE("shift space", shift_space) {
    {
        Harness harness;
        harness.type("su3");
        harness.expect_direct_commit("你 ", Key("space").with(kShift));
        RAWKEY_ASSERT(harness.preedit().empty());
    }
    {
        Harness harness;
        RAWKEY_ASSERT(!harness.key_accepted("Shift+space"));
        RAWKEY_ASSERT(harness.preedit().empty());
    }
}

RAWKEY_SUITE("shift space toggles full-width output", shift_space_width) {
    Harness harness;
    harness.set_config_json(R"({"shift_space_toggles_width":true})");

    RAWKEY_ASSERT(!harness.key_accepted("Shift+Control+space"));
    harness.key("Shift+1");
    harness.expect_commit("！");

    RAWKEY_ASSERT(harness.key_accepted("Shift+space"));
    RAWKEY_ASSERT(harness.commits().size() == 1);
    harness.expect_direct_commit("Ａ", Key("Shift+a"));
    harness.expect_direct_commit("５", Key("KP_5"));
    harness.expect_direct_commit("　", Key("space"));

    harness.type("su3");
    harness.key("Shift+1");
    RAWKEY_ASSERT(harness.preedit() == "你！");
    RAWKEY_ASSERT(harness.key_accepted("Shift+space"));
    RAWKEY_ASSERT(harness.preedit() == "你！");
    harness.expect_commit("你！");
    RAWKEY_ASSERT(!harness.key_accepted("Shift+a"));

    harness.key("Shift+space");
    harness.set_config_json("{}");
    harness.type("su3");
    harness.expect_direct_commit("你 ", Key("Shift+space"));
}

RAWKEY_SUITE("shift space preserves Chinese punctuation", shift_space_punctuation) {
    for (bool smart : {false, true}) {
        HarnessOptions options;
        options.config.shift_space_toggles_width = true;
        options.config.smart_english = smart;
        Harness chewing(options);
        options.config.punctuation_style = "apple";
        Harness apple(options);
        for (bool full_width : {false, true}) {
            if (full_width) {
                chewing.key("Shift+space");
                apple.key("Shift+space");
            }
            for (const auto* key : {"[", "]", "Shift+,", "Shift+.", "{", "}", "\""}) {
                chewing.key(key);
            }
            chewing.expect_commit("「」，。『』；");
            apple.key("\\");
            apple.key("'");
            apple.key("'");
            apple.expect_commit("、‘’");
        }
    }
}

RAWKEY_SUITE("shift space toggles smart input width", shift_space_smart_width) {
    HarnessOptions options;
    options.config.smart_english = true;
    options.config.shift_space_toggles_width = true;
    Harness harness(options);

    harness.type("hello");
    RAWKEY_ASSERT(harness.preedit() == "hello");
    RAWKEY_ASSERT(harness.key_accepted("Shift+space"));
    RAWKEY_ASSERT(harness.commits().empty());
    RAWKEY_ASSERT(harness.preedit() == "ｈｅｌｌｏ");
    harness.key("space");
    RAWKEY_ASSERT(harness.preedit() == "ｈｅｌｌｏ　");
    harness.expect_commit("ｈｅｌｌｏ　");
}

RAWKEY_SUITE("shift tap switches language independently of width", shift_tap_language) {
    using namespace llavon::ime;
    Harness harness;
    const Key left(keysym::ShiftLeft);
    const Key right(keysym::ShiftRight);
    harness.key(left);
    harness.key(left.released());
    RAWKEY_ASSERT(!harness.session()->english_mode);

    harness.set_config_json(R"({"shift_toggles_language":true,"shift_space_toggles_width":true})");
    harness.type("su3");
    RAWKEY_ASSERT(harness.preedit() == "你");
    RAWKEY_ASSERT(!harness.key_accepted(left));
    RAWKEY_ASSERT(harness.preedit() == "你");
    RAWKEY_ASSERT(!harness.key_accepted(left.released()));
    RAWKEY_ASSERT(harness.session()->english_mode);
    RAWKEY_ASSERT(harness.preedit().empty());
    RAWKEY_ASSERT(harness.last_commit() == "你");
    RAWKEY_ASSERT(!harness.key_accepted("a"));

    harness.key(left);
    RAWKEY_ASSERT(harness.key_accepted("Shift+space"));
    harness.key(left.released());
    RAWKEY_ASSERT(harness.session()->english_mode);
    harness.expect_direct_commit("ａ", Key("a"));
    harness.expect_direct_commit("Ａ", Key("Shift+a"));
    harness.expect_direct_commit("１", Key("KP_1"));
    harness.expect_direct_commit("！", Key("Shift+1"));
    harness.expect_direct_commit("　", Key("Space"));

    for (const auto* key : {"Ctrl+c", "Ctrl+v", "Alt+a", "Left", "BackSpace"}) {
        RAWKEY_ASSERT(!harness.key_accepted(key));
    }
    harness.key(left);
    RAWKEY_ASSERT(!harness.key_accepted("Shift+Left"));
    harness.key(left.released());
    RAWKEY_ASSERT(harness.session()->english_mode);
    harness.key(left);
    harness.key(right);
    harness.key(left.released());
    harness.key(right.released());
    RAWKEY_ASSERT(harness.session()->english_mode);

    harness.key(right);
    harness.key(right.released());
    RAWKEY_ASSERT(!harness.session()->english_mode);
    harness.type("su3");
    harness.expect_commit("你");
    RAWKEY_ASSERT(harness.session()->full_width);
}

RAWKEY_SUITE("holding Shift past the tap timeout keeps the language", shift_tap_timeout) {
    HarnessOptions options;
    options.config.shift_toggles_language = true;
    Harness harness(options);
    const Key shift(llavon::ime::keysym::ShiftLeft);
    harness.key(shift);
    std::this_thread::sleep_for(std::chrono::milliseconds(300));
    harness.key(shift.released());
    RAWKEY_ASSERT(!harness.session()->english_mode);
    harness.key(shift);
    harness.key(shift.released());
    RAWKEY_ASSERT(harness.session()->english_mode);
}

RAWKEY_SUITE("shift tap allows private Chinese composition", shift_tap_sensitive_chinese) {
    HarnessOptions options;
    options.config.shift_toggles_language = true;
    int samples = 0;
    options.on_training_commit = [&](const auto&, std::u16string_view) { ++samples; };
    Harness harness(options);
    harness.host().set_sensitive(true);
    harness.type("su3");
    RAWKEY_ASSERT(harness.preedit() == "你");
    harness.expect_commit("你");
    RAWKEY_ASSERT(harness.last_commit() == "你");
    RAWKEY_ASSERT(samples == 0);
}

RAWKEY_SUITE("shift tap follows input context and sensitive fields bypass conversion", shift_tap_context) {
    const Key shift(llavon::ime::keysym::ShiftLeft);
    Harness harness;
    harness.set_config_json(R"({"shift_toggles_language":true,"shift_space_toggles_width":true})");
    harness.key(shift);
    harness.key(shift.released());
    harness.key("Shift+Space");
    harness.host().set_sensitive(true);
    RAWKEY_ASSERT(!harness.key_accepted("a"));
    RAWKEY_ASSERT(!harness.key_accepted("Shift+Space"));
    harness.key(shift);
    harness.key(shift.released());
    RAWKEY_ASSERT(harness.session()->english_mode && harness.session()->full_width);
    harness.host().set_sensitive(false);

    harness.use_context(2);
    RAWKEY_ASSERT(!harness.session()->english_mode && !harness.session()->full_width);
    harness.use_context(1);
    RAWKEY_ASSERT(harness.session()->english_mode && harness.session()->full_width);
    harness.key(shift);
    harness.focus_out();
    harness.activate();
    harness.key(shift.released());
    RAWKEY_ASSERT(harness.session()->english_mode);
    harness.set_config_json(R"({"shift_space_toggles_width":true})");
    RAWKEY_ASSERT(!harness.session()->english_mode && harness.session()->full_width);
}
