import luvar 1.0

Page {
    name: "ListenBrainz 2"
    guid: "{3c92ef3b-d3d7-43e0-a5e0-07f814a055fb}"
    parent: "tools"

    Toggle { id: on; label: "Enable submission"; setting: "{f2a8a44c-8a82-4cf5-a34f-41efbed82d8e}" }

    Group {
        title: "ListenBrainz API"
        enabled: on.checked
        Password { label: "User token:"; setting: "{3d9164f6-b3b0-403f-b142-447c5ddf4f15}" }
        Text { label: "API URL:"; setting: "{136af1b5-f717-4217-de59-97cc17b3a143}"; help: "https://api.listenbrainz.org/1/submit-listens if it is empty" }
    }
    Group {
        title: "Listens"
        enabled: on.checked
        Toggle { label: "For multi-value ARTIST tags, send first value only"; setting: "{c9f4c44d-799b-40f6-b2bd-4b53b4ea164c}" }
        Toggle { label: "Submit Media Library tracks only"; setting: "{9175b5e1-eea1-44b2-99c3-45009dff9f7b}" }
        Toggle { label: "Submit version details of the player and the ListenBrainz component"; setting: "{9733b0e7-d549-40ab-b4c0-90993727aecd}" }
        Toggle { id: skip; label: "Skip submitting these tracks:"; setting: "{1c79e372-4304-45f4-81ab-729749ce5eed}" }
        Text { label: "Query:"; setting: "{c026551f-fa92-4917-a5be-284f9b6d80df}"; enabled: skip.checked }
    }
    Group {
        title: "About"
        Link { text: "More about this component"; url: "https://github.com/phw/foo_listenbrainz2" }
    }
}
