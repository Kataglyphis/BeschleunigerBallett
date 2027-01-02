# Changed (2027-01-02, the interface tests look for a button without drawing the scene)

- A test that presses a button first moves the pointer down the panel and asks ImGui what lies under it. Each of these
  steps drew the whole 3D scene. They only lay out the editor now. Every click, and every check after it, still draws.
- `TheModelTabEditsThePickedMaterialAndTheScenesLights` took 429 s of every pull request, more than any other test. On
  riscv64 `TheModelTabAddsStepsAndRemovesEmitters` ran into its limit of three hours.
- Five interface tests that waited for the night run in every pull request again.
