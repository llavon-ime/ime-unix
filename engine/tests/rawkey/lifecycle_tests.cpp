#include "raw_key_harness.hpp"

#include "protocol/protocol.hpp"

using namespace llavon::ime::rawkey;

RAWKEY_SUITE("update readiness observes composition without committing", update_readiness) {
    Harness harness;
    harness.set_config("SmartEnglish", "False");
    harness.type("su");
    RAWKEY_ASSERT(!harness.update_ready());
    for (int attempt = 0; attempt < 3; ++attempt) {
        RAWKEY_ASSERT(!harness.composition_empty());
        RAWKEY_ASSERT(harness.preedit() == "ㄋㄧ");
        RAWKEY_ASSERT(harness.commits().empty());
    }
    harness.key("3");
    RAWKEY_ASSERT(!harness.composition_empty());
    RAWKEY_ASSERT(harness.preedit() == "你");
    RAWKEY_ASSERT(harness.commits().empty());
    harness.expect_commit("你");
    RAWKEY_ASSERT(harness.update_ready());
    RAWKEY_ASSERT(harness.composition_empty());
    RAWKEY_ASSERT(harness.commits().size() == 1);

    harness.type("su");
    harness.key("Escape");
    RAWKEY_ASSERT(harness.composition_empty());
    RAWKEY_ASSERT(harness.commits().size() == 1);
}

RAWKEY_SUITE("update readiness covers every attached client", update_all_clients) {
    Harness harness;
    harness.set_config("SmartEnglish", "False");
    harness.type("su");
    harness.use_context(2);
    RAWKEY_ASSERT(harness.composition_empty());
    RAWKEY_ASSERT(!harness.update_ready());
    harness.type("su3");
    harness.expect_commit("你");
    RAWKEY_ASSERT(!harness.update_ready());
    harness.use_context(1);
    RAWKEY_ASSERT(harness.preedit() == "ㄋㄧ");
    RAWKEY_ASSERT(harness.commits().size() == 1);
    harness.key("Escape");
    RAWKEY_ASSERT(harness.update_ready());
    RAWKEY_ASSERT(harness.preedit().empty());
    RAWKEY_ASSERT(harness.commits().size() == 1);
}

RAWKEY_SUITE("lifecycle", lifecycle) {
    // Focus-out commits a complete composition.
    {
        Harness harness;
        harness.set_config("SmartEnglish", "False");
        harness.type("su3");
        harness.expect_focus_out_commit("你");
        RAWKEY_ASSERT(harness.preedit().empty());
    }

    // Focus-out also commits an unresolved smart-English pending token.
    {
        Harness harness;
        harness.set_config("SmartEnglish", "True");
        harness.type("hello");
        harness.expect_focus_out_commit("hello");
        RAWKEY_ASSERT(harness.preedit().empty());
    }

    // An unfinished bopomofo reading is discarded rather than committed.
    {
        Harness harness;
        harness.set_config("SmartEnglish", "False");
        harness.type("su");
        harness.focus_out();
        RAWKEY_ASSERT(harness.preedit().empty());
        RAWKEY_ASSERT(harness.session()->context_text.empty());
    }

    // An explicit client reset never commits, even with a complete segment.
    {
        Harness harness;
        harness.set_config("SmartEnglish", "False");
        harness.type("su3");
        auto* session = harness.session();
        RAWKEY_ASSERT(session != nullptr);
        const auto generation = session->prediction.generation;
        harness.reset();
        RAWKEY_ASSERT(harness.preedit().empty());
        RAWKEY_ASSERT(session->empty());
        RAWKEY_ASSERT(session->buffer.empty());
        RAWKEY_ASSERT(session->context_text.empty());
        RAWKEY_ASSERT(session->prediction.generation == generation + 1);
    }

    // Config changes settle exact pending keys as literals, clear the mixed
    // decision, invalidate prediction, and close an existing model session.
    {
        Harness harness;
        harness.set_config("SmartEnglish", "True");
        harness.type("hello");
        auto* session = harness.session();
        RAWKEY_ASSERT(session != nullptr);
        llavon::ime::protocol::SessionId session_id{};
        session_id[0] = 0x44;
        session->prediction.session_id = session_id;
        const auto generation = session->prediction.generation;

        harness.set_config("SmartEnglish", "False");
        RAWKEY_ASSERT(session->pending_token.empty());
        RAWKEY_ASSERT(!session->mixed_decision.active());
        RAWKEY_ASSERT(session->buffer.commit_text() == std::u16string(u"hello"));
        RAWKEY_ASSERT(!session->prediction.session_open());
        RAWKEY_ASSERT(session->prediction.generation == generation + 1);
    }
}

// Leaving the field keeps the text the user can read; only unfinished
// readings are dropped. Engine-committed paths: Linux deactivation (switching
// input methods, server-side preedit) and macOS -commitComposition:.
RAWKEY_SUITE("leaving the field keeps converted text and drops unfinished readings", focus_out_partial_reading) {
    for (const bool smart : {false, true}) {
        for (const std::string boundary : {"deactivate", "commit composition"}) {
            Harness harness;
            harness.set_config("SmartEnglish", smart ? "True" : "False");
            harness.type("su3cl3");
            if (smart) harness.key("space");
            const auto converted = harness.preedit();
            RAWKEY_ASSERT(converted == "你好");
            harness.type("s");
            const auto shown = harness.preedit();
            RAWKEY_ASSERT(shown != converted);
            if (boundary == "deactivate") harness.focus_out();
            else harness.commit_composition();
            // Plain Bopomofo drops the half syllable; smart input already
            // shows the trailing key as pending text and keeps it.
            RAWKEY_ASSERT(harness.commits() == std::vector<std::string>{smart ? shown : converted});
            RAWKEY_ASSERT(harness.composition_empty());
        }
    }

    // Literals before the half syllable are visible text too.
    {
        Harness harness;
        harness.set_config("SmartEnglish", "False");
        harness.type("su3");
        harness.key("Shift+comma");
        const auto shown = harness.preedit();
        RAWKEY_ASSERT(shown == "你，");
        harness.type("c");
        harness.commit_composition();
        RAWKEY_ASSERT(harness.commits() == std::vector<std::string>{shown});
    }

    // An unfinished reading in the middle is dropped too, not the text around it.
    {
        Harness harness;
        harness.set_config("SmartEnglish", "False");
        harness.type("su3cl3");
        harness.key("Left");
        harness.key("Left");
        harness.type("s");
        RAWKEY_ASSERT(harness.preedit() == "ㄋ你好");
        harness.commit_composition();
        RAWKEY_ASSERT(harness.commits() == std::vector<std::string>{"你好"});
    }

    // A composition that is only a half syllable still commits nothing.
    for (const std::string boundary : {"deactivate", "commit composition"}) {
        Harness harness;
        harness.set_config("SmartEnglish", "False");
        harness.type("su");
        if (boundary == "deactivate") harness.focus_out();
        else harness.commit_composition();
        RAWKEY_ASSERT(harness.commits().empty());
        RAWKEY_ASSERT(harness.composition_empty());
    }


    // An explicit client reset still never commits.
    {
        Harness harness;
        harness.set_config("SmartEnglish", "False");
        harness.type("su3cl3s");
        harness.reset();
        RAWKEY_ASSERT(harness.commits().empty());
        RAWKEY_ASSERT(harness.composition_empty());
    }
}

// A Linux client with a client preedit inserts it itself on focus loss. The
// engine must not insert it again, but it still happened: quote sides and
// training samples follow it as they would follow an engine commit.
RAWKEY_SUITE("a client-committed preedit is recorded but not committed again", client_committed_focus_out) {
    for (const bool client_committed : {false, true}) {
        HarnessOptions options;
        int samples = 0;
        options.on_training_commit = [&](const llavon::ime::InputEffect::CommitSample&, std::u16string_view) {
            ++samples;
        };
        Harness harness(options);
        harness.set_configs({{"SmartEnglish", "True"}, {"PunctuationStyle", "apple"}});
        harness.type("su3'");
        const auto shown = harness.preedit();
        if (client_committed) harness.client_committed_focus_out();
        else harness.focus_out();
        RAWKEY_ASSERT(harness.composition_empty());
        RAWKEY_ASSERT(harness.commits() == (client_committed ? std::vector<std::string>{}
                                                             : std::vector<std::string>{shown}));
        RAWKEY_ASSERT(samples == 1);
        // The next quote closes the pair either way.
        harness.type("su3'");
        RAWKEY_ASSERT(harness.preedit() != shown);
    }

    // A client preedit with an unfinished reading was inserted verbatim; no
    // training sample describes it.
    HarnessOptions options;
    int samples = 0;
    options.on_training_commit = [&](const llavon::ime::InputEffect::CommitSample&, std::u16string_view) {
        ++samples;
    };
    Harness harness(options);
    harness.set_config("SmartEnglish", "False");
    harness.type("su3s");
    harness.client_committed_focus_out();
    RAWKEY_ASSERT(harness.commits().empty());
    RAWKEY_ASSERT(harness.composition_empty());
    RAWKEY_ASSERT(samples == 0);
}
