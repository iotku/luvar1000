// Of foo_described_settings.cpp. The last lines of each part are wrong on purpose
import luvar 1.0

Windows {
    Page {
        name: "Described"; guid: "{5e771265-0000-4000-8000-000000000100}"; parent: "input"

        Toggle { id: on; label: "On"; setting: "{5e771265-0000-4000-8000-000000000001}"; help: "what it is" }
        Text { id: words; label: "Words:"; setting: "{5e771265-0000-4000-8000-000000000003}"; enabled: on.checked }
        Folder { id: folder; label: "Folder:"; setting: "{5e771265-0000-4000-8000-000000000003}" } // that one is taken
        Group {
            title: "Numbers"
            visible: on.checked || rate.value == 48000
            Number { id: count; label: "Count:"; setting: "{5e771265-0000-4000-8000-000000000002}"; from: -5; to: 5000000000; suffix: "times" }
            Number { id: level; label: "Level:"; setting: "{5e771265-0000-4000-8000-000000000004}"; from: 0; to: 1; stepSize: 0.05 }
            Row {
                Choice { id: rate; label: "Rate:"; setting: "{5e771265-0000-4000-8000-000000000005}"; options: ["44.1 kHz", "48 kHz"]; values: [44100, 48000] }
                Choice { id: mode; setting: "{5e771265-0000-4000-8000-000000000006}"; options: ["Slow", "Fast"]; values: ["slow", "fast"]; enabled: rate.value != 44100 }
            }
        }
        Group {
            title: "Older"
            Toggle { id: older_on; label: "Older on"; setting: "{5e771265-0000-4000-8000-000000000011}" }
            Number { id: older_count; label: "Older count:"; setting: "{5e771265-0000-4000-8000-000000000012}" }
            Text { id: older_words; label: "Older words:"; setting: "{5e771265-0000-4000-8000-000000000013}" }
            Number { id: older_level; label: "Older level:"; setting: "{5e771265-0000-4000-8000-000000000014}"; type: "double"; stepSize: 0.1 }
            Link { text: "More"; url: "https://example.org/" }
        }
        Group {
            title: "Wrong"
            Toggle { label: "Unknown"; setting: "{5e771265-0000-4000-8000-0000000000ff}" }
            Toggle { label: "A text"; setting: "{5e771265-0000-4000-8000-000000000006}" }
            Number { label: "Too short"; setting: "{5e771265-0000-4000-8000-000000000015}"; type: "double" }
        }
    }
    Page {
        name: "Buttons"; guid: "{5e771265-0000-4000-8000-000000000030}"; parent: "input"

        Text { id: server; label: "Server:"; setting: "{5e771265-0000-4000-8000-000000000007}" }
        Number { id: times; label: "Times:"; setting: "{5e771265-0000-4000-8000-000000000002}"; from: 0; to: 99 }
        Row {
            Button { id: test; label: "Test"; saves: true }
            Button { id: broken; label: "Broken"; question: "Break it?" }
        }
        Button { id: slow; label: "Slow" }
        Button { id: change; label: "Change"; enabled: server.value != "" }
        Button { id: nobody; label: "Nobody" }
    }
    Page {
        name: "Lists"; guid: "{5e771265-0000-4000-8000-000000000040}"; parent: "input"

        Choice { id: library; label: "Library:"; setting: "{5e771265-0000-4000-8000-000000000008}"; help: "Which one" }
        Choice { id: device; label: "Device:"; setting: "{5e771265-0000-4000-8000-000000000002}"; enabled: library.value != "none" }
        Choice { id: size; label: "Size:"; setting: "{5e771265-0000-4000-8000-000000000005}"; options: ["Small", "Large"]; values: [1, 44100] }
        Row {
            Button { id: german; label: "In German"; question: "Really?" }
            Button { id: again; label: "Again" }
        }
        Choice { id: absent; setting: "{5e771265-0000-4000-8000-000000000003}" }
    }
    Dialog {
        title: "Described DSP"; dsp: "{5e771265-0000-4000-8000-000000000020}"
        Number { id: gain; label: "Gain:"; at: 0; type: "float"; from: 0; to: 2; stepSize: 0.1 }
        Toggle { id: off; label: "Off"; at: 4 }
        Choice { id: channel; label: "Channel:"; at: 5; type: "int32"; options: ["All", "Left"]; values: [-1, 0]; enabled: !off.checked }
        Button { id: louder; label: "Louder" }
        Number { at: 6; type: "int32" } // ends behind the preset
    }
}
