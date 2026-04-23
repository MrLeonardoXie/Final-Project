const state = {
  manifest: null,
  currentVideo: null,
  metadataSource: 'prediction',
  metadata: null,
  currentSegmentIndex: -1,
  isTimelineDragging: false,
  isProgrammaticSeek: false,
  timelineClickSuppressed: false,
};

const dom = {
  videoSelect: document.getElementById('videoSelect'),
  metadataSelect: document.getElementById('metadataSelect'),
  player: document.getElementById('player'),
  timeline: document.getElementById('timeline'),
  segmentList: document.getElementById('segmentList'),
  currentSegmentLabel: document.getElementById('currentSegmentLabel'),
  currentSegmentRange: document.getElementById('currentSegmentRange'),
  contentOnlyToggle: document.getElementById('contentOnlyToggle'),
  skipAdButton: document.getElementById('skipAdButton'),
  nextSegmentButton: document.getElementById('nextSegmentButton'),
  summaryText: document.getElementById('summaryText'),
};

function formatTime(seconds) {
  const total = Math.max(0, Math.floor(seconds));
  const hours = Math.floor(total / 3600);
  const minutes = Math.floor((total % 3600) / 60);
  const secs = total % 60;
  return [hours, minutes, secs]
    .map((value, index) => (index === 0 ? String(value).padStart(2, '0') : String(value).padStart(2, '0')))
    .join(':');
}

function findSegmentIndex(time) {
  if (!state.metadata) return -1;
  const epsilon = 0.001;
  return state.metadata.segments.findIndex(segment => time + epsilon >= segment.start && time < segment.end - epsilon);
}

function updateActiveSegment() {
  const index = findSegmentIndex(dom.player.currentTime);
  state.currentSegmentIndex = index;
  const segments = state.metadata?.segments || [];
  const segment = index >= 0 ? segments[index] : null;

  dom.currentSegmentLabel.textContent = segment ? segment.label.toUpperCase() : '-';
  dom.currentSegmentRange.textContent = segment ? `${formatTime(segment.start)} - ${formatTime(segment.end)}` : '-';

  document.querySelectorAll('.timeline-segment').forEach((node, nodeIndex) => {
    node.classList.toggle('active', nodeIndex === index);
  });
  document.querySelectorAll('.segment-item').forEach((node, nodeIndex) => {
    node.classList.toggle('active', nodeIndex === index);
  });

  if (dom.contentOnlyToggle.checked && segment && segment.label !== 'content' && !state.isTimelineDragging && !state.isProgrammaticSeek) {
    skipCurrentAd();
  }
}

function getTimelineDuration() {
  if (Number.isFinite(dom.player.duration) && dom.player.duration > 0) {
    return dom.player.duration;
  }
  return state.metadata?.duration_seconds || state.currentVideo?.duration_seconds || 0;
}

function clampTime(time) {
  const duration = getTimelineDuration();
  const upperBound = duration > 0 ? duration - 0.05 : time;
  return Math.max(0, Math.min(time, upperBound));
}

function applySeek(time, preservePlayback = true) {
  const targetTime = clampTime(time);
  const wasPlaying = preservePlayback && !dom.player.paused && !dom.player.ended;

  state.isProgrammaticSeek = true;
  try {
    dom.player.currentTime = targetTime;
  } catch (error) {
    console.warn('Video seek failed:', error);
  }
  updateActiveSegment();
  dom.player.addEventListener('seeked', updateActiveSegment, {once: true});
  window.setTimeout(() => {
    state.isProgrammaticSeek = false;
  }, 150);

  if (wasPlaying) {
    dom.player.play().catch(() => {});
  }
}

function seekTo(time, options = {}) {
  const preservePlayback = options.preservePlayback !== false;
  if (dom.player.readyState === 0) {
    dom.player.addEventListener('loadedmetadata', () => applySeek(time, preservePlayback), {once: true});
    dom.player.load();
    return;
  }
  applySeek(time, preservePlayback);
}

function skipCurrentAd(event) {
  event?.preventDefault();
  const segments = state.metadata?.segments || [];
  const index = findSegmentIndex(dom.player.currentTime);
  if (index < 0) return;
  const segment = segments[index];
  if (segment.label === 'ad') {
    seekTo(segment.end + 0.02);
  }
}

function goToNextSegment(event) {
  event?.preventDefault();
  const segments = state.metadata?.segments || [];
  const index = findSegmentIndex(dom.player.currentTime);
  if (index >= 0 && index + 1 < segments.length) {
    seekTo(segments[index + 1].start);
  }
}

function seekFromTimelineEvent(event) {
  const duration = getTimelineDuration();
  if (duration <= 0) return;
  const rect = dom.timeline.getBoundingClientRect();
  const ratio = Math.max(0, Math.min(1, (event.clientX - rect.left) / rect.width));
  seekTo(ratio * duration, {preservePlayback: true});
}

function installTimelineScrubbing() {
  dom.timeline.addEventListener('pointerdown', event => {
    if (event.button !== 0) return;
    event.preventDefault();
    state.isTimelineDragging = true;
    state.timelineClickSuppressed = false;
    dom.timeline.setPointerCapture(event.pointerId);
    seekFromTimelineEvent(event);
  });

  dom.timeline.addEventListener('pointermove', event => {
    if (!state.isTimelineDragging) return;
    event.preventDefault();
    state.timelineClickSuppressed = true;
    seekFromTimelineEvent(event);
  });

  const finishDrag = event => {
    if (!state.isTimelineDragging) return;
    state.isTimelineDragging = false;
    if (dom.timeline.hasPointerCapture(event.pointerId)) {
      dom.timeline.releasePointerCapture(event.pointerId);
    }
    updateActiveSegment();
  };

  dom.timeline.addEventListener('pointerup', finishDrag);
  dom.timeline.addEventListener('pointercancel', finishDrag);

  dom.timeline.addEventListener('click', event => {
    if (state.timelineClickSuppressed) {
      event.preventDefault();
      event.stopPropagation();
      state.timelineClickSuppressed = false;
    }
  }, true);
}

function renderTimeline() {
  dom.timeline.innerHTML = '';
  const segments = state.metadata?.segments || [];
  const duration = state.metadata?.duration_seconds || state.currentVideo?.duration_seconds || 1;

  segments.forEach((segment, index) => {
    const element = document.createElement('button');
    element.className = `timeline-segment ${segment.label}`;
    element.style.flex = String((segment.end - segment.start) / duration);
    element.title = `${segment.label}: ${formatTime(segment.start)} - ${formatTime(segment.end)}`;
    element.textContent = segment.label === 'content' ? 'Content' : 'Ad';
    element.type = 'button';
    element.addEventListener('click', event => {
      event.preventDefault();
      event.stopPropagation();
      if (state.timelineClickSuppressed) {
        state.timelineClickSuppressed = false;
        return;
      }
      seekTo(segment.start);
    });
    if (index === state.currentSegmentIndex) {
      element.classList.add('active');
    }
    dom.timeline.appendChild(element);
  });
}

function renderSegmentList() {
  dom.segmentList.innerHTML = '';
  const segments = state.metadata?.segments || [];
  const counts = segments.reduce((acc, segment) => {
    acc[segment.label] = (acc[segment.label] || 0) + (segment.end - segment.start);
    return acc;
  }, {});
  dom.summaryText.textContent = `Content ${formatTime(counts.content || 0)} | Ad ${formatTime(counts.ad || 0)}`;

  segments.forEach((segment, index) => {
    const row = document.createElement('div');
    row.className = 'segment-item';
    if (index === state.currentSegmentIndex) {
      row.classList.add('active');
    }

    const description = document.createElement('div');
    description.innerHTML = `
      <strong>${formatTime(segment.start)} - ${formatTime(segment.end)}</strong><br>
      <span>${(segment.end - segment.start).toFixed(2)} s</span>
    `;

    const pill = document.createElement('span');
    pill.className = `pill ${segment.label}`;
    pill.textContent = segment.label;

    const jumpButton = document.createElement('button');
    jumpButton.type = 'button';
    jumpButton.textContent = 'Jump';
    jumpButton.addEventListener('click', event => {
      event.preventDefault();
      seekTo(segment.start);
    });

    row.appendChild(description);
    row.appendChild(pill);
    row.appendChild(jumpButton);
    dom.segmentList.appendChild(row);
  });
}

async function loadMetadata() {
  if (!state.currentVideo) return;
  const path = state.metadataSource === 'ground_truth'
    ? state.currentVideo.ground_truth_path
    : state.currentVideo.prediction_path;
  const response = await fetch(path);
  state.metadata = await response.json();
  renderTimeline();
  renderSegmentList();
  updateActiveSegment();
}

async function setVideo(videoId) {
  state.currentVideo = state.manifest.videos.find(video => video.id === videoId);
  dom.player.src = state.currentVideo.video_path;
  await loadMetadata();
}

async function initialize() {
  const response = await fetch('manifest.json');
  state.manifest = await response.json();
  state.metadataSource = state.manifest.default_metadata_source || 'prediction';
  dom.metadataSelect.value = state.metadataSource;

  state.manifest.videos.forEach(video => {
    const option = document.createElement('option');
    option.value = video.id;
    option.textContent = video.title;
    dom.videoSelect.appendChild(option);
  });

  dom.videoSelect.addEventListener('change', event => setVideo(event.target.value));
  dom.metadataSelect.addEventListener('change', async event => {
    state.metadataSource = event.target.value;
    await loadMetadata();
  });
  dom.player.addEventListener('timeupdate', updateActiveSegment);
  dom.player.addEventListener('loadedmetadata', updateActiveSegment);
  dom.skipAdButton.addEventListener('click', skipCurrentAd);
  dom.nextSegmentButton.addEventListener('click', goToNextSegment);
  installTimelineScrubbing();

  await setVideo(state.manifest.videos[0].id);
}

initialize().catch(error => {
  console.error(error);
  dom.summaryText.textContent = 'Failed to load player manifest. Run the pipeline first.';
});
