# Why one project's memories can sit far apart on the map

Investigation for issue #5. A project with three memories (local installation, release publishing, a pull request workflow) showed two dots close together and the third across the brain.

## Method

`WindowTest::projectNotesFollowMeaning` rebuilds the case with synthetic vectors only: 118 notes in seven projects plus personal notes, and a target project whose cosine similarities (about .83, .77 and .66) are close to the reported ones (.857, .725 and .657). Each of the six other projects also keeps a workflow note, and those notes are closer to the target's workflow note (.80 to .82) than its own release note is. The test starts from the app's topic layout on the real surface sites, runs `arrangeByMeaning`, and repeats this for four topic orders. During the investigation the same harness also measured the screen distance from 60 camera angles and compared runs with and without those cross-project workflow notes.

## Findings

- **The viewing angle cannot create a split.** The globe uses an orthographic camera, so the screen distance between two dots is at most their 3D distance times the zoom. Turning the brain can hide a separation, or push one dot to the back, where it is dimmed. It can never make two neighbors look far apart.
- **Mutual nearest neighbors stay together.** In every run, the median mutual nearest pair were each other's 2nd or 3rd nearest dot, and the worst pair was between 7th and 16th. Running the optimizer again changed nothing, so it had settled, not stopped early.
- **The far dot is a near tie in content.** The workflow note's link to the installation note (.66) is close to the typical similarity in this library, about .59, so the layout gives it little weight. Its pull toward the release note (.77) and toward other projects' workflow notes (.80 to .82) is about equal. Depending on the starting topic order, it landed beside its project (2nd nearest to release) or among the other workflow notes (20 to 49 dots from installation). Without the cross-project workflow notes, the workflow note always stayed beside the release note (at most 9th nearest). In one run it was still 17th nearest to installation, because that link is weak.

So the split reflects meaning: the note sits with what it is most like, which can be another project's notes. Project membership is not part of the layout. Color shows it.

## Decision

Keep the layout. Weighting by project would separate related notes from different projects, and that discovery is the map's purpose. Clusters by project already exist in the topic layout used before vectors are indexed.

One change: while a search or filter is active (including selecting a project), the legend used to replace "By meaning · Color shows topic" with a match count, so the explanation disappeared exactly when a project's dots were lit up. It then read, for example, "3 search matches · Placed by meaning".

On December 27, 2026 the whole line was removed from the memory map to keep it uncluttered. The **Topic** and **Meaning** switch at the bottom shows which layout is on, the list shows the number of matches, and a library over 700 notes shows "700 of 812 shown" beside the title.

Not done: a project-aware view, such as a separate small map of one project's notes. Reconsider it if people still read distance as project. Usability questions, such as whether people read color as project, need real users and were not tested. Agent recall and stored memories are unaffected.
