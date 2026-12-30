// Checks that issues came through one of the issue forms in .github/ISSUE_TEMPLATE.
//
//   node issue_form_check.mjs check    a new issue was opened (GITHUB_EVENT_PATH): label it "needs-triage"; when the
//                                      body is not a form, a required field is empty or a bug report lacks the
//                                      launcher's diagnostic report, also label it "needs-form" and comment what is
//                                      missing; label a bug report from a GPU other than
//                                      Adreno "gpu-unsupported", or "gpu-mali" for a Mali or Immortalis GPU when the
//                                      port has the PanVK renderer (the label only: closing is the maintainer's call)
//   node issue_form_check.mjs sweep    for open issues labelled "needs-form": take the label off once the body is
//                                      complete; close with a comment those whose request is older than GRACE_DAYS
//
// Whether the port has the PanVK renderer comes from android/port.json, and its package from the Android manifest, so
// this file is the same in every port.
// It is a copy: the original is in android-port-devkit (skill go-public), whose tools/github_files.py writes it here.
//
// Owners, members and collaborators are never checked. DRY_RUN=1 logs the write calls instead of making them.
// Runs from .github/workflows/issue-form.yml with GITHUB_REPOSITORY and GITHUB_TOKEN set.
import { readFileSync } from 'node:fs';
import { pathToFileURL } from 'node:url';

const REPO = process.env.GITHUB_REPOSITORY;
const TOKEN = process.env.GITHUB_TOKEN;
const DRY_RUN = Boolean(process.env.DRY_RUN);
const TRUSTED = new Set(['OWNER', 'MEMBER', 'COLLABORATOR']);
const MARKER = '<!-- issue-form-check -->';
const LABEL_TRIAGE = 'needs-triage';
const LABEL_FORM = 'needs-form';
const LABEL_GPU = 'gpu-unsupported';
const LABEL_MALI = 'gpu-mali';
const GRACE_DAYS = 7;
const PORT_SPEC = process.env.PORT_SPEC ?? new URL('../../android/port.json', import.meta.url);
const PORT_MANIFEST = process.env.PORT_MANIFEST ?? new URL('../../android/app/AndroidManifest.xml', import.meta.url);
const REPORT = 'Diagnostic report';

// Required fields per form, by the label text GitHub writes as "### <label>" in the issue body.
// These must match the labels in .github/ISSUE_TEMPLATE/bug_report.yml and feature_request.yml.
const FORMS = {
  bug: {
    detect: 'What happens',
    required: ['Existing issues', 'One problem per issue', 'Project priorities', 'What happens', REPORT],
  },
  feature: {
    detect: 'Request',
    required: ['Existing issues', 'One request per issue', 'Project priorities', 'Request'],
  },
};

// Split an issue body into its "### heading" sections. Form fields rendered by GitHub look like "### Device",
// then a blank line, then the reporter's text.
export function sections(body) {
  const map = new Map();
  const parts = (body ?? '').split(/^### (.+?)\s*$/m);
  for (let i = 1; i < parts.length; i += 2) map.set(parts[i].trim(), (parts[i + 1] ?? '').trim());
  return map;
}

// A field is filled when it has text other than GitHub's "_No response_". A checkbox field (lines "- [ ]" or
// "- [x]") is filled when at least one box is ticked.
export function filled(text) {
  if (text === undefined || text === '' || text === '_No response_') return false;
  if (/^- \[[ xX]\]/m.test(text)) return /^- \[[xX]\]/m.test(text);
  return true;
}

// Returns the form name ("bug" or "feature") or null when the body is not from either form.
export function detectForm(secs) {
  if (secs.has(FORMS.bug.detect)) return 'bug';
  if (secs.has(FORMS.feature.detect)) return 'feature';
  return null;
}

// Returns whether the text holds the launcher's diagnostic report of this port, wherever the reporter pasted it: its
// lines "Package:", "Version:", "GPU:" and "Renderer:", with the port's own package. A report from a launcher older than
// a line that was added later still counts. Without a launcher there is no report: saying so is enough.
export function hasReport(text, portPackage) {
  const line = (name) => new RegExp(`^[ \\t]*${name}:[ \\t]*(\\S.*)$`, 'm').exec(text ?? '')?.[1].trim();
  const name = line('Package');
  if (name === undefined) return /launcher\b.{0,30}(\bnot|n['’]t)\s+open/i.test(text ?? '');
  return name === portPackage && ['Version', 'GPU', 'Renderer'].every((field) => line(field) !== undefined);
}

// The package in the text of an Android manifest.
export function packageOf(manifest) {
  return /<manifest\b[^>]*?\spackage="([^"]+)"/.exec(manifest)?.[1];
}

// Returns the required fields that are empty, or null when no form matches. The diagnostic report is missing when
// its field holds something else.
export function missingFields(body, portPackage) {
  const secs = sections(body);
  const form = detectForm(secs);
  if (!form) return null;
  return FORMS[form].required.filter((heading) =>
    (heading === REPORT ? !hasReport(body, portPackage) : !filled(secs.get(heading))));
}

// True when a distribution of the port offers a renderer of the kind "panvk": Mali GPUs are then supported
// experimentally.
export function supportsMali(spec) {
  const offered = new Set((spec.distributions ?? []).flatMap((distribution) => distribution.renderers ?? []));
  return (spec.renderers?.modes ?? []).some((mode) => mode.kind === 'panvk' && offered.has(mode.id));
}

// The label for the reporter's GPU, or null for an Adreno one or an unknown one. The GPU line of the pasted diagnostic
// report names it ("GPU: Adreno (TM) 740 (Qualcomm); ..."). A feature request has no report, so it is never labelled.
export function gpuLabel(body, mali) {
  const line = /^[ \t]*GPU:(.*)$/m.exec(body ?? '')?.[1] ?? '';
  // Mali first: launchers without the PanVK renderer end its line with "not supported by this port (only Adreno)" too.
  // That ending is also why the other GPUs come before Adreno.
  if (/mali|immortalis/i.test(line)) return mali ? LABEL_MALI : LABEL_GPU;
  if (/xclipse|powervr|not supported by this port/i.test(line)) return LABEL_GPU;
  return null;
}

function portPackage() {
  return packageOf(readFileSync(PORT_MANIFEST, 'utf8'));
}

async function labelGpu(issue) {
  if (detectForm(sections(issue.body)) !== 'bug') return;
  const gpu = gpuLabel(issue.body, supportsMali(JSON.parse(readFileSync(PORT_SPEC, 'utf8'))));
  if (!gpu) return;
  await addLabels(issue.number, [gpu]);
  console.log(`#${issue.number}: GPU other than Adreno; labelled ${gpu}`);
}

async function api(path, options = {}) {
  const method = options.method ?? 'GET';
  if (DRY_RUN && method !== 'GET') {
    console.log(`[dry-run] ${method} ${path} ${options.body ?? ''}`);
    return null;
  }
  const res = await fetch(`https://api.github.com/repos/${REPO}/${path}`, {
    ...options,
    headers: {
      Authorization: `Bearer ${TOKEN}`,
      Accept: 'application/vnd.github+json',
      'X-GitHub-Api-Version': '2022-11-28',
      'Content-Type': 'application/json',
    },
  });
  if (!res.ok) throw new Error(`${method} ${path}: ${res.status} ${await res.text()}`);
  return res.status === 204 ? null : res.json();
}

async function addLabels(number, labels) {
  await api(`issues/${number}/labels`, { method: 'POST', body: JSON.stringify({ labels }) });
}

async function removeLabel(number, label) {
  await api(`issues/${number}/labels/${encodeURIComponent(label)}`, { method: 'DELETE' });
}

async function comment(number, body) {
  await api(`issues/${number}/comments`, { method: 'POST', body: JSON.stringify({ body }) });
}

async function close(number, body) {
  await comment(number, body);
  await api(`issues/${number}`, { method: 'PATCH', body: JSON.stringify({ state: 'closed', state_reason: 'not_planned' }) });
}

function requestText(problem) {
  return `${MARKER}
${problem}

Please edit this issue or open a new one using the issue form, so the required fields are filled in. The form is at [New issue](https://github.com/${REPO}/issues/new/choose).

If the fields are not filled in within ${GRACE_DAYS} days, this issue will be closed.`;
}

// What the comment says about missing fields. The diagnostic report gets its own words, because the field can be
// filled and still hold no report.
export function problemText(missing) {
  const empty = missing.filter((field) => field !== REPORT);
  const parts = empty.length ? [`The required fields are empty: ${empty.join(', ')}.`] : [];
  if (missing.includes(REPORT)) {
    parts.push('The diagnostic report is missing or is not from this port. In the launcher, open **Diagnostics**, tap **Copy diagnostic report**, then edit this issue and paste it there. If you already pasted a crash report, keep it and add the diagnostic report below it.');
  }
  return parts.join('\n\n');
}

async function check() {
  const event = JSON.parse(readFileSync(process.env.GITHUB_EVENT_PATH, 'utf8'));
  const issue = event.issue;
  if (!issue || issue.pull_request) return;

  await addLabels(issue.number, [LABEL_TRIAGE]);

  if (TRUSTED.has(issue.author_association)) return;

  const secs = sections(issue.body);
  const form = detectForm(secs);
  if (!form) {
    await addLabels(issue.number, [LABEL_FORM]);
    await comment(issue.number, requestText('This report does not match one of the issue forms (bug report or feature request), so it is missing the required fields.'));
    console.log(`#${issue.number}: no form detected; labelled ${LABEL_FORM}`);
    return;
  }

  await labelGpu(issue);

  const missing = missingFields(issue.body, portPackage());
  if (missing.length === 0) {
    console.log(`#${issue.number}: ${form} form complete`);
    return;
  }

  await addLabels(issue.number, [LABEL_FORM]);
  await comment(issue.number, requestText(problemText(missing)));
  console.log(`#${issue.number}: ${form} form missing ${missing.join(', ')}; labelled ${LABEL_FORM}`);
}

async function sweep() {
  const issues = await api(`issues?state=open&labels=${LABEL_FORM}&per_page=100`);
  const cutoff = Date.now() - GRACE_DAYS * 24 * 60 * 60 * 1000;
  for (const issue of issues ?? []) {
    if (issue.pull_request) continue;
    if (missingFields(issue.body, portPackage())?.length !== 0) {
      // Still incomplete: close once our request is older than the grace period.
      const comments = await api(`issues/${issue.number}/comments?per_page=100`);
      const request = (comments ?? []).find((c) => c.body?.includes(MARKER));
      if (!request) continue;
      if (Date.parse(request.created_at) <= cutoff) {
        await close(issue.number, `Closed: the required form fields were not filled in within ${GRACE_DAYS} days. Please open a new issue using the form.`);
        console.log(`#${issue.number}: closed (request older than ${GRACE_DAYS} days)`);
      }
    } else {
      // Complete now: the reporter edited the body, so take the label off. The report may name the GPU only now.
      await labelGpu(issue);
      await removeLabel(issue.number, LABEL_FORM);
      console.log(`#${issue.number}: form complete; removed ${LABEL_FORM}`);
    }
  }
}

async function main() {
  if (process.argv[2] === 'sweep') return sweep();
  return check();
}

// Run only when executed directly, so the parsing helpers can be imported by tests.
if (process.argv[1] && import.meta.url === pathToFileURL(process.argv[1]).href) {
  main().catch((err) => {
    console.error(err);
    process.exit(1);
  });
}
