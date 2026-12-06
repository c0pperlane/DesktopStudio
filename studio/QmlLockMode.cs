using System;
using Json = System.Collections.Generic.Dictionary<string, object>;

namespace DesktopStudio
{
    // QML shells' lock screen (qmlhost\CONTRACT.md "lockMode", "lockTakeover"): shell.json "lockMode" is "shell" (default:
    // the shell's own lock screen is the lock, unlocked with the Windows password or Windows Hello) or
    // "windows" (the shell's lock screen, then Windows' own lock). QmlHost reads it at every lock, so no
    // restart is needed. "lockTakeover" (default true, only with "shell"): while the shell runs, Win+L, sleep and
    // idle show the shell's lock and Windows' own lock is turned off; QmlHost restores Windows' settings when the
    // shell stops (also after a crash).
    internal sealed partial class Editor
    {
        internal const string QmlLockModeLabel="Use the shell's lock screen as the lock";
        internal const string QmlLockModeExplain="On: locking shows the shell's lock screen and you unlock it with your Windows password, PIN or Windows Hello. It blocks Windows shortcuts while it is up, but it is not a security boundary: Ctrl+Alt+Del can still open Task Manager and end it. Off: the shell's lock screen appears, then Windows locks as well.";
        internal const string QmlLockTakeoverLabel="Use the shell's lock screen for Win+L, sleep and idle (turns off Windows' own lock while the shell runs)";
        internal const string QmlLockTakeoverExplain="While the shell runs, Win+L, going to sleep and the shell's idle timeout show its lock screen, and Windows no longer locks itself: Lock in Ctrl+Alt+Del and the Start menu is unavailable, and sign-in on wake, the screen saver lock and Dynamic Lock are off. Your Windows settings come back when the shell stops, also after a crash. Policies set by your organisation still apply.";

        internal static bool QmlUsesShellLock(Json manifest)
        {
            object v;
            if(manifest==null || !manifest.TryGetValue("lockMode",out v) || v==null)return true;
            return !String.Equals(Convert.ToString(v).Trim(),"windows",StringComparison.OrdinalIgnoreCase);
        }

        internal static bool QmlUsesLockTakeover(Json manifest)
        {
            if(!QmlUsesShellLock(manifest))return false;
            object v;
            if(!manifest.TryGetValue("lockTakeover",out v) || v==null)return true;
            return !(v is bool) || (bool)v;
        }

        void QmlLockModeCheck(QmlShell shell)
        {
            Check(QmlLockModeLabel,QmlUsesShellLock(shell.Manifest),v=>{
                try{shell.Manifest["lockMode"]=v?"shell":"windows";QmlShells.Save(shell);
                    Note(v?shell.Name+"'s lock screen is the lock.":shell.Name+"'s lock screen also locks Windows.");}
                catch(Exception e){NoteError("Could not save "+shell.Name+". "+e.GetBaseException().Message);}
                RebuildInspector();
            });
            Explain(QmlLockModeExplain);
            if(!QmlUsesShellLock(shell.Manifest))return;
            Check(QmlLockTakeoverLabel,QmlUsesLockTakeover(shell.Manifest),v=>{
                try{shell.Manifest["lockTakeover"]=v;QmlShells.Save(shell);
                    Note(v?"Win+L, sleep and idle show "+shell.Name+"'s lock screen while it runs.":"Windows keeps its own lock while "+shell.Name+" runs.");}
                catch(Exception e){NoteError("Could not save "+shell.Name+". "+e.GetBaseException().Message);}
            });
            Explain(QmlLockTakeoverExplain);
        }
    }
}
