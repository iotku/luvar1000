import luvar 1.0

Page {
    name: "PMD Decoder"
    guid: "{ea2369b2-f82e-425a-bd39-2f4dcfe19e38}"
    parent: "input"

    Folder { label: "YM2608 (OPNA) drum samples:"; setting: "{ce37a2ee-7527-4b30-8b42-7f37a91e02ec}" }
    Toggle { label: "Use PPS to play drum sounds"; setting: "{21f735d9-60da-4d0e-bb1b-537001f41e89}" }
    Toggle { label: "Use SSG to play drum sounds"; setting: "{d1995716-c1db-4ee4-addb-d0e0d3350048}" }

    Group {
        title: "Playback"
        Choice {
            id: mode
            label: "Mode:"
            setting: "{156f3382-e0b5-462c-b656-1695c6390154}"
            options: ["Loop never", "Loop", "Loop with fade out", "Loop forever"]
        }
        Number { label: "Loop count:"; setting: "{c85c30a0-c18d-4033-8235-1be71c3eaa17}"; from: 1; to: 4294967295; enabled: mode.value == 1 || mode.value == 2 }
        Number { label: "Fade out duration:"; setting: "{dd824b3e-65ce-451d-8ebc-cd6e70d4ab5c}"; from: 1; to: 4294967295; suffix: "ms"; enabled: mode.value == 2 }
    }
}
