using System;
using System.Collections.Generic;
using System.Linq;
using System.Management;
using System.Threading;
using System.Threading.Tasks;
using System.Windows.Threading;
using Windows.Foundation;
using Windows.UI.Notifications;
using Windows.UI.Notifications.Management;

namespace DesktopStudio.Panels
{
    internal sealed class IslandSources : IDisposable
    {
        readonly Dispatcher dispatcher;
        readonly Action<bool, int, bool> presentLevel;
        readonly Action<string, string, string> presentNotification;
        volatile bool disposed;

        IndicatorAudio audio;
        int audioQueued, reconnect;
        int lastVolume = -1;
        bool lastMute;

        Task<ManagementEventWatcher> brightnessWatcher;
        readonly Dictionary<string, int> brightnessLevels = new Dictionary<string, int>(StringComparer.OrdinalIgnoreCase);
        readonly Dictionary<string, int> pendingBrightness = new Dictionary<string, int>(StringComparer.OrdinalIgnoreCase);
        bool brightnessQueued;

        UserNotificationListener listener;
        bool subscribed, reading;
        DispatcherTimer fallback;
        IAsyncInfo snapshotOperation;
        readonly HashSet<uint> pendingToasts = new HashSet<uint>();
        bool notificationQueued;
        Arrivals arrivals;

        internal IslandSources(Dispatcher dispatcher, bool volume, bool brightness, bool notifications,
            Action<bool, int, bool> presentLevel, Action<string, string, string> presentNotification)
        {
            this.dispatcher = dispatcher;
            this.presentLevel = presentLevel;
            this.presentNotification = presentNotification;
            Post(delegate {
                if (volume) {
                    audio = new IndicatorAudio(AudioChanged);
                    ReadAudio(true);
                }
                if (brightness) brightnessWatcher = Task.Run((Func<ManagementEventWatcher>)StartBrightness);
                if (notifications) StartNotifications();
            });
        }

        void Post(Action action)
        {
            if (!disposed && !dispatcher.HasShutdownStarted)
                dispatcher.BeginInvoke((Action)delegate { if (!disposed) action(); });
        }

        void AudioChanged(bool defaultDeviceChanged)
        {
            if (defaultDeviceChanged) Interlocked.Exchange(ref reconnect, 1);
            if (Interlocked.Exchange(ref audioQueued, 1) == 0) Post(delegate {
                Interlocked.Exchange(ref audioQueued, 0);
                ReadAudio(Interlocked.Exchange(ref reconnect, 0) != 0);
            });
        }

        void ReadAudio(bool newDevice)
        {
            try {
                if (newDevice) audio.Connect();
                bool muted;
                int value = audio.Read(out muted);
                VolumeReading(value, muted, newDevice);
            } catch (Exception) {
                // The default endpoint may disappear. Its enumerator stays subscribed for a replacement.
                lastVolume = -1;
            }
        }

        void VolumeReading(int value, bool muted, bool newDevice)
        {
            bool changed = !newDevice && lastVolume >= 0 && (lastVolume != value || lastMute != muted);
            lastVolume = value;
            lastMute = muted;
            if (changed) presentLevel(false, value, muted);
        }

        ManagementEventWatcher StartBrightness()
        {
            ManagementEventWatcher watcher = null;
            try {
                if (disposed) return null;
                watcher = new ManagementEventWatcher(IndicatorBrightness.Namespace,
                    "SELECT InstanceName,Brightness FROM WmiMonitorBrightnessEvent");
                watcher.EventArrived += BrightnessChanged;
                watcher.Start();
                return watcher;
            } catch (Exception) {
                // External monitors and some display drivers do not expose this WMI provider.
                if (watcher != null) watcher.Dispose();
                return null;
            }
        }

        void BrightnessChanged(object sender, EventArrivedEventArgs args)
        {
            try {
                using (var sample = args.NewEvent) {
                    string monitor = sample["InstanceName"] as string;
                    object raw = sample["Brightness"];
                    if (raw == null || String.IsNullOrEmpty(monitor)) return;
                    int value = Convert.ToInt32(raw);
                    if (value >= 0 && value <= 100) QueueBrightness(monitor, value);
                }
            } catch (ManagementException) { } catch (ObjectDisposedException) { }
        }

        void QueueBrightness(string monitor, int value)
        {
            lock (pendingBrightness) {
                if (disposed) return;
                pendingBrightness[monitor] = value;
                if (brightnessQueued) return;
                brightnessQueued = true;
            }
            Post(delegate {
                KeyValuePair<string, int>[] levels;
                lock (pendingBrightness) {
                    levels = pendingBrightness.ToArray();
                    pendingBrightness.Clear();
                    brightnessQueued = false;
                }
                foreach (var item in levels) BrightnessReading(item.Key, item.Value);
            });
        }

        void BrightnessReading(string monitor, int value)
        {
            int previous;
            if (brightnessLevels.TryGetValue(monitor, out previous) && previous == value) return;
            brightnessLevels[monitor] = value;
            presentLevel(true, value, false);
        }

        // Keep only notification identities. Toast text is fetched just before presentation.
        sealed class Arrivals
        {
            readonly DateTimeOffset enabledAt;
            readonly HashSet<Tuple<uint, DateTimeOffset>> recent = new HashSet<Tuple<uint, DateTimeOffset>>();
            readonly Queue<Tuple<uint, DateTimeOffset>> order = new Queue<Tuple<uint, DateTimeOffset>>();
            Dictionary<uint, DateTimeOffset> snapshot = new Dictionary<uint, DateTimeOffset>();

            internal Arrivals(DateTimeOffset enabledAt) { this.enabledAt = enabledAt; }

            internal bool New(uint id, DateTimeOffset created)
            {
                return created >= enabledAt && !recent.Contains(Tuple.Create(id, created));
            }

            internal void Delivered(uint id, DateTimeOffset created)
            {
                var identity = Tuple.Create(id, created);
                if (!recent.Add(identity)) return;
                order.Enqueue(identity);
                if (order.Count > 256) recent.Remove(order.Dequeue());
            }

            internal List<KeyValuePair<uint, DateTimeOffset>> Snapshot(Dictionary<uint, DateTimeOffset> next)
            {
                var added = new List<KeyValuePair<uint, DateTimeOffset>>();
                foreach (var item in next) {
                    DateTimeOffset previous;
                    if ((!snapshot.TryGetValue(item.Key, out previous) || previous != item.Value) && New(item.Key, item.Value))
                        added.Add(item);
                }
                snapshot = next;
                return added.OrderBy(item => item.Value).ToList();
            }
        }

        // Without package identity, new toasts are read from Windows' notification history.
        System.IO.FileSystemWatcher history;
        long historyOrder;
        int historyQueued;
        void StartHistory()
        {
            try {
                if (!NotificationHistory.Available) return;
                var latest = NotificationHistory.Read(0, 1);
                historyOrder = latest.Count > 0 ? latest[0].Order : 0;
                history = NotificationHistory.Watch(delegate {
                    if (Interlocked.Exchange(ref historyQueued, 1) != 0) return;
                    // The history is written in a transaction; read once it has settled.
                    Task.Delay(350).ContinueWith(t => Post(ReadHistory));
                });
            } catch (Exception) { StopHistory(); }
        }
        void ReadHistory()
        {
            Interlocked.Exchange(ref historyQueued, 0);
            try {
                foreach (var toast in NotificationHistory.Read(historyOrder, 10).OrderBy(t => t.Order)) {
                    historyOrder = Math.Max(historyOrder, toast.Order);
                    presentNotification(toast.Row.App, toast.Row.Title, toast.Row.Body);
                }
            } catch (Exception) { }
        }
        void StopHistory()
        {
            if (history != null) { history.Dispose(); history = null; }
        }

        void StartNotifications()
        {
            try {
                if (!NotificationPanel.HasIdentity()) { StartHistory(); return; }
                listener = UserNotificationListener.Current;
                if (!CanRead()) return;
                arrivals = new Arrivals(DateTimeOffset.UtcNow);
                try {
                    listener.NotificationChanged += NotificationChanged;
                    subscribed = true;
                } catch (Exception) {
                    // Some Windows builds provide snapshots but reject the foreground event.
                    fallback = new DispatcherTimer(DispatcherPriority.Background, dispatcher) {
                        Interval = TimeSpan.FromSeconds(8)
                    };
                    fallback.Tick += SnapshotTick;
                    ReadSnapshot();
                }
            } catch (Exception) { StopNotifications(); }
        }

        bool CanRead()
        {
            if (disposed || listener == null) return false;
            if (listener.GetAccessStatus() == UserNotificationListenerAccessStatus.Allowed) return true;
            StopNotifications();
            return false;
        }

        void NotificationChanged(UserNotificationListener sender, UserNotificationChangedEventArgs args)
        {
            lock (pendingToasts) {
                if (disposed) return;
                if (args.ChangeKind == UserNotificationChangedKind.Removed) {
                    pendingToasts.Remove(args.UserNotificationId);
                    return;
                }
                pendingToasts.Add(args.UserNotificationId);
                if (notificationQueued) return;
                notificationQueued = true;
            }
            Post(delegate {
                uint[] ids;
                lock (pendingToasts) {
                    ids = pendingToasts.ToArray();
                    pendingToasts.Clear();
                    notificationQueued = false;
                }
                foreach (uint id in ids) Deliver(id, null);
            });
        }

        void Deliver(uint id, DateTimeOffset? expected)
        {
            try {
                if (!CanRead()) return;
                // Re-resolve a queued ID: it may have been dismissed or reused since the event/snapshot.
                var item = listener.GetNotification(id);
                if (item == null || (expected.HasValue && item.CreationTime != expected.Value) ||
                    !arrivals.New(id, item.CreationTime)) return;
                var row = NotificationPanel.Read(item);
                arrivals.Delivered(id, item.CreationTime);
                presentNotification(row.App, row.Title, row.Body);
            } catch (Exception) { } // A toast can expire between obtaining its ID and reading its binding.
        }

        void SnapshotTick(object sender, EventArgs args) { ReadSnapshot(); }

        async void ReadSnapshot()
        {
            if (disposed || fallback == null || reading) return;
            fallback.Stop();
            reading = true;
            try {
                if (!CanRead()) return;
                var operation = listener.GetNotificationsAsync(NotificationKinds.Toast);
                snapshotOperation = operation;
                var rows = await NotificationPanel.Complete(operation);
                if (!CanRead()) return;
                var stamps = new Dictionary<uint, DateTimeOffset>();
                foreach (var item in rows) stamps[item.Id] = item.CreationTime;
                foreach (var item in arrivals.Snapshot(stamps)) Deliver(item.Key, item.Value);
            } catch (Exception) { }
            finally {
                reading = false;
                snapshotOperation = null;
                if (!disposed && fallback != null) fallback.Start();
            }
        }

        void StopNotifications()
        {
            StopHistory();
            if (snapshotOperation != null) {
                try { snapshotOperation.Cancel(); } catch (Exception) { }
                snapshotOperation = null;
            }
            if (fallback != null) {
                fallback.Stop();
                fallback.Tick -= SnapshotTick;
                fallback = null;
            }
            if (subscribed) {
                try { listener.NotificationChanged -= NotificationChanged; } catch (Exception) { }
                subscribed = false;
            }
            listener = null;
            arrivals = null;
            lock (pendingToasts) pendingToasts.Clear();
        }

        public void Dispose()
        {
            if (disposed) return;
            disposed = true;
            StopNotifications();
            if (audio != null) audio.Dispose();
            if (brightnessWatcher != null) brightnessWatcher.ContinueWith(task => {
                var watcher = task.Result;
                if (watcher == null) return;
                watcher.EventArrived -= BrightnessChanged;
                try { watcher.Stop(); } catch (Exception) { }
                finally { watcher.Dispose(); }
            }, TaskScheduler.Default);
        }

        internal static void Test()
        {
            var levels = new List<string>();
            using (var source = new IslandSources(Dispatcher.CurrentDispatcher, false, false, false,
                (light, value, mute) => levels.Add((light ? "b" : "v") + value + (mute ? "m" : "")), delegate { })) {
                source.VolumeReading(20, false, true);
                source.VolumeReading(20, false, false);
                source.VolumeReading(20, true, false);
                source.VolumeReading(62, false, true);
                source.VolumeReading(63, false, false);
                source.BrightnessReading("Display1", 32);
                source.BrightnessReading("display1", 32);
                source.BrightnessReading("Display2", 32);
                if (!levels.SequenceEqual(new[]{"v20m","v63","b32","b32"}))
                    throw new InvalidOperationException("Island hardware event filtering failed.");
                source.QueueBrightness("Display1", 40);
                source.QueueBrightness("Display1", 41);
                Dispatcher.CurrentDispatcher.Invoke(DispatcherPriority.Background, (Action)delegate { });
                if (levels.Count != 5 || levels.Last() != "b41")
                    throw new Exception("Island did not coalesce queued brightness changes.");
                source.QueueBrightness("Display1", 44);
            }
            Dispatcher.CurrentDispatcher.Invoke(DispatcherPriority.Background, (Action)delegate { });
            if (levels.Count != 5) throw new Exception("A disabled island received a queued hardware callback.");
            var start = DateTimeOffset.UtcNow;
            var after = start.AddSeconds(2);
            var old = start.AddMinutes(-2);
            var feed = new Arrivals(start);
            var first = feed.Snapshot(new Dictionary<uint, DateTimeOffset>{{3, old},{8, after}});
            if (first.Count != 1 || first[0].Key != 8 || feed.New(3, old)) throw new Exception("Island replayed its backlog.");
            feed.Delivered(8, after);
            if (feed.Snapshot(new Dictionary<uint, DateTimeOffset>{{8, after}}).Count != 0 || feed.New(8, after))
                throw new Exception("Island repeated a notification.");
            if (feed.Snapshot(new Dictionary<uint, DateTimeOffset>()).Count != 0 ||
                feed.Snapshot(new Dictionary<uint, DateTimeOffset>{{8, after}}).Count != 0)
                throw new Exception("Island replayed a dismissed toast.");
            if (feed.Snapshot(new Dictionary<uint, DateTimeOffset>{{8, after.AddSeconds(1)}}).Count != 1)
                throw new Exception("Island lost a new toast with a reused id.");
        }
    }
}
