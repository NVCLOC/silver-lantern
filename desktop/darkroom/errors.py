"""Plain-language classification of bridge and workflow errors.

The native bridge is unchanged: it reports one ``ERR`` line and exits. This
module turns the stable phrases it and the sequence pipeline emit into a
short summary plus an actionable hint. The raw error is always retained; a
classification never hides the engine's own message.
"""

from __future__ import annotations

import re
from dataclasses import dataclass


@dataclass(frozen=True)
class ErrorDetail:
    summary: str
    hint: str


_RULES: tuple[tuple[tuple[str, ...], str, str], ...] = (
    (("failed its checksum", "checksum"),
     "An SLN entry did not match its stored checksum.",
     "The container is damaged. Import the original CR2 files again, or recover the "
     "intact entries into a new SLN. Originals are never modified."),
    (("incomplete", "interrupted write"),
     "The SLN container was not committed completely.",
     "Use the recovery prompt when importing it. The damaged file is kept unchanged."),
    (("work directory is busy", "lock"),
     "Another development is using this job's work folder.",
     "Wait for the running job to finish or cancel it, then retry. Do not delete the "
     "job folder while a job is running."),
    (("journal is unreadable",),
     "The resumable journal failed its integrity check.",
     "Retry starts this job from the beginning. The verified output bands are discarded "
     "rather than trusted."),
    (("fusion stopped at band", "finished bands are kept"),
     "Development was interrupted during fusion.",
     "Press Retry. The verified bands in the job folder are reused and development "
     "continues from the first unfinished band."),
    (("output would replace one of its own sources", "aliases one of its own sources"),
     "An output path points at one of the source files.",
     "Choose a different output folder or name. Originals are opened read-only and are "
     "never used as output."),
    (("desktop development takes 1..", "too many sln entries", "exposure count"),
     "The exposure count is outside the desktop limit.",
     "Desktop development takes 1 to 64 exposures; registered fusion needs at least two. "
     "The camera's eight-exposure policy does not apply here."),
    (("cannot replace output file", "cannot create the sln container"),
     "The output file could not be written.",
     "Check that the output folder exists and is writable, that the file is not open in "
     "another program, and that there is free disk space."),
    (("cannot create", "cannot open", "cannot write"),
     "A required file or folder could not be opened.",
     "Check permissions and free space for the output folder and the darkroom data folder."),
    (("out of memory", "memory budget", "ram budget", "peak rss"),
     "The job ran out of memory or exceeded its RAM budget.",
     "Close other applications or raise the RAM budget in the Sequence tab, then retry. "
     "Finished bands are kept for registered development."),
    (("film profile", "load_profile", "cannot load film"),
     "The film profile could not be loaded.",
     "Choose another engine profile from the Film tab. The built-in profiles ship under "
     "engine/profiles."),
    (("lut", "cube", "sl3d"),
     "The custom LUT could not be applied.",
     "Import the LUT into the Library and choose it again. A .cube must declare "
     "LUT_3D_SIZE between 2 and 65 and, if declared, sRGB input/output."),
    (("needs at least two", "at least two exposures"),
     "Registered development needs at least two exposures.",
     "Choose blend for a single frame, or include a second accepted exposure."),
    (("calibration",),
     "The sensor calibration profile could not be applied.",
     "Choose a valid profile.json in the Film tab, or clear the calibration."),
    (("not found", "no such file", "cannot find"),
     "A source file is missing.",
     "The file may have been moved or renamed after import. Re-import the folder; the "
     "sidecar only stores references."),
    (("cannot load cr2", "not a cr2", "decode", "raw"),
     "The RAW file could not be decoded.",
     "Confirm that this is a genuine Canon EOS 30D CR2 and that the file still opens. "
     "Nothing was written to the original."),
    (("cancelled",),
     "The job was cancelled.",
     "Partial output was removed. Registered development keeps its verified bands, so "
     "Retry resumes where it stopped."),
)


def explain(text: str) -> ErrorDetail:
    """Classify a bridge/workflow error without discarding its text."""
    raw = str(text or "").strip()
    lowered = raw.casefold()
    # Whole words only: "lut" must not match "absolute", "raw" not "withdraw".
    for needles, summary, hint in _RULES:
        if any(re.search(rf"\b{re.escape(needle)}\b", lowered) for needle in needles):
            return ErrorDetail(summary, hint)
    first = raw.splitlines()[0].strip() if raw else "The job failed."
    if len(first) > 180:
        first = first[:177].rstrip() + "…"
    return ErrorDetail(
        first or "The job failed.",
        "Open Details for the complete bridge output. Source files were not modified.",
    )


def format_error(text: str) -> str:
    detail = explain(text)
    return f"{detail.summary}\n\n{detail.hint}"
