# Manual action contract

Manual actions are observations requested from the owner. They do not prove a
hardware requirement through a host fixture.

1. Define a step with `category: "manual"`, `evidence: "host"` or
   `evidence: "hardware"`, and a concrete Russian `manual_instruction`.
2. The runner returns `manual_required` and pauses the suite.
3. The owner either calls `confirm_manual(step_id)` after performing the exact
   instruction or calls `skip_manual(step_id)`.
4. The report keeps `manual_confirmation`, instruction, status and order.

Manual observations must be redacted before export. Do not enter passwords,
tokens, cookies, personal file contents, arbitrary commands or private paths.
For a physical check, use `evidence: "hardware"` and `requires_hardware: true`;
the host core will keep it `blocked` until a later hardware-capable runner
exists. `passed` from a synthetic fixture is prohibited.

Restricted actions follow a separate explicit capability protocol. A test-data
capability names one synthetic dataset and allowed step IDs. The owner must
confirm the exact effect using:

`dataset_id|step_id|expected effect`

Without both the scoped capability and exact confirmation, the step remains
`blocked`. This protocol never authorizes product data, real SD, firmware,
recovery, settings, deletion or overwrite.
