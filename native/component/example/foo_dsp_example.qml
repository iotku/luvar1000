// The dialog of foo_dsp_example.cpp. What its button does is there. To the extent possible, this file is in the public domain.
import luvar 1.0

Dialog {
    title: "Example gain"; dsp: "{d4e17a52-6b0c-4f39-8a71-2ec5901fb368}"

    Number { id: gain; label: "Gain:"; at: 0; type: "float"; from: -20; to: 20; stepSize: 0.1; suffix: "dB" }
    Button { id: measure; label: "Measure"; help: "Listens for three seconds, and makes that as loud as it can be" }
}
