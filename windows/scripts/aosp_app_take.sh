# aosp_app_take.sh -- sourced, not run: which of android-all 14's classes are AOSP's app layer in
# Win.apk (docs/research/aosp-app.md). build_aosp_app.sh puts them (and what they need) into
# lib/aosp-app.jar; build_java.sh compiles the framework against them, since the framework has no
# Activity, Application, Instrumentation, LoadedApk, ActivityThread or framework Fragment of its own,
# so that both agree on one list.
#
# The lifecycle and what drives it in the app's process. A nested class goes with its outer one, but
# for ActivityManager's TaskDescription (AOSP's Activity builds one from its theme; Win.apk's
# ActivityManager lacks its setters), taken alone: Win.apk's ActivityManager stays. ToolbarActionBar
# is Activity's setActionBar(Toolbar): without it the verifier cannot check Activity, and the
# framework's class-data sharing archive leaves Activity out.
#
# Then platform classes apps extend or implement that Win.apk has no class of (PLATFORM_TAKE below):
# R8 puts a stand-in for each such class into an app built for an older minSdk, a class whose static
# initializer throws NoClassDefFoundError; on a device the boot class path's class wins over it, so
# here the platform's must exist too, or the app's stand-in is loaded and its first subclass dies.
# Google Play services' slice providers (android.app.slice.SliceProvider) were the first: it crashed
# at every start installing them. A nested class of one of Win.apk's own (NsdManager's
# ServiceInfoCallback, WifiManager's LocalOnlyHotspotCallback) is declared in Win.apk's class instead.
#
# Then what a manifest is read into (PARSED_TAKE below): IntentFilter, ComponentName, PatternMatcher,
# Signature and the activity, service, provider and permission records. Win.apk's own named no host
# class and the rest of the framework uses nothing of them AOSP's lack; AOSP's manifest parser needs
# members Win.apk's had not (docs/research/core-compat.md, section 6).
#
# And AOSP's manifest parser itself (PARSER_TAKE below): ParsingPackageUtils, what it parses into
# (the parsed components, PackageImpl) and the few classes of the package manager those name. They
# are the system server's on a device; here they run in the app's process, as the package service
# does (docs/research/core-compat.md, section 6). With them PackageInfoUtils, which makes the
# records PackageManager hands out from a parse: a permission's and a permission group's so far
# (they need no state of the package; the others do).
#
#   aosp_app_take <android-all's entry list>    prints the class files to take, one per line

# android.app.slice: the slice provider and its manager (an in-process ISliceManager answers it,
# windows/java/aosp_app SliceService). android.app.appsearch, android.net.wifi.aware and .rtt: whole
# packages, as on a device; their managers are not handed out (getSystemService answers null).
# MediaRoute2ProviderService: a media route provider's service, with the AIDL it is bound through.
# android.safetycenter: the whole package (Google Play reports to it), with the two helpers of its
# module its builders call (jarjar's Preconditions and SdkLevel); its manager is handed out over an
# in-process ISafetyCenterManager with Safety Center off (windows/java/aosp_app SafetyCenterService).
# android.content.om: the whole package, with no manager handed out (AOSP's DocumentsUI names it).
# android.speech.tts: the whole package, TextToSpeech with the engine's side of it (TextToSpeechService);
# Windows' voices are the engine (com.macapk.loader.HostSpeechService).
# ShortcutManager and ShortcutInfo, over an in-process IShortcutService (windows/java/aosp_app ShortcutService).
# MimeIconUtils: ContentResolver.getTypeInfo's icons and labels, from framework-res.
# Rational, SpannableString, SpannedString, MimeTypeMap and libcore's MimeMap with the factory of the
# platform's types: no apps extend them, but AOSP's need nothing of Win.apk's (build_aosp_app.sh adds the
# lists the factory reads, res/*.mime.types).
PLATFORM_TAKE='android/app/slice/.*|android/app/appsearch/.*|android/net/wifi/(aware|rtt)/.*|android/safetycenter/.*|android/content/om/.*|android/speech/tts/.*'
PLATFORM_TAKE+='|com/android/internal/util/MimeIconUtils|android/util/Rational|android/text/(SpannableString|SpannableStringInternal|SpannedString)|android/webkit/MimeTypeMap'
PLATFORM_TAKE+='|android/content/pm/(ShortcutManager|ShortcutInfo|AppSearchShortcut(Info|Person)|IShortcutService|Capability|CapabilityParams)([$].*)?'
PLATFORM_TAKE+='|android/content/type/DefaultMimeMapFactory|libcore/content/type/MimeMap([$].*)?'
PLATFORM_TAKE+='|android/permission/jarjar/com/android/(internal/util/Preconditions|modules/utils/build/SdkLevel)'
PLATFORM_TAKE+='|android/media/(MediaRoute2ProviderService|MediaRoute2ProviderInfo|IMediaRoute2ProviderService'
PLATFORM_TAKE+='|IMediaRoute2ProviderServiceCallback)([$].*)?'

# DATA_TAKE: classes that hold or format data and reach nothing of the host, which Win.apk had written
# again with members missing (docs/research/core-compat.md, section 5): org.json, whose tokener lacked
# eight public methods; the media, Bluetooth, MIDI and job records; ErrnoException, whose
# message lacked the error's name; and what they name. libcore's Os with its wrappers, whole, for that
# message (Libcore.os.strerror): the graphics' and resources' closures each take a part of it, and which
# part depends on what the framework lacks. Its Linux is Win.apk's (windows/java/aosp_res).
DATA_TAKE='org/json/.*|android/media/(ExifInterface|ExifInterfaceUtils|AudioFormat|MediaFormat|MediaDescription)|android/media/midi/MidiDeviceInfo'
DATA_TAKE+='|android/bluetooth/BluetoothClass|android/bluetooth/le/(ScanRecord|BluetoothLeUtils|TransportDiscoveryData|TransportBlock)'
DATA_TAKE+='|android/system/ErrnoException|android/net/MacAddress|android/net/connectivity/com/android/net/module/util/MacAddressUtils'
DATA_TAKE+='|android/app/job/JobWorkItem|android/text/BidiFormatter'
DATA_TAKE+='|libcore/io/(Libcore|Os|ForwardingOs|BlockGuardOs)|dalvik/system/SocketTagger'

PARSED_TAKE='android/os/PatternMatcher|android/content/(IntentFilter|ComponentName)'
PARSED_TAKE+='|android/content/pm/(PermissionInfo|PermissionGroupInfo|Signature|ActivityInfo|ServiceInfo|ProviderInfo|ApplicationInfo)'

PARSER_TAKE='com/android/server/pm/(pkg/component|pkg/parsing|parsing/pkg|split)/[^/]*'
PARSER_TAKE+='|com/android/server/pm/(SharedUidMigration|permission/CompatibilityPermissionInfo|parsing/(PackageInfoUtils|ParsedComponentStateUtils))([$].*)?'
PARSER_TAKE+='|com/android/server/pm/pkg/(AndroidPackage|AndroidPackageSplit|AndroidPackageSplitImpl|PackageState(|Internal)|PackageUserState(|Internal|Default|Utils))([$].*)?'
PARSER_TAKE+='|android/app/AppDetailsActivity|android/content/pm/PackageParser[$](Callback|PackageParserException)'
PARSER_TAKE+='|com/android/internal/util/SizedInputStream|android/permission/PermissionManager[$]SplitPermissionInfo'
PARSER_TAKE+='|android/annotation/StringRes'
PARSER_TAKE+='|android/content/pm/parsing/[^/]*|android/content/pm/parsing/result/[^/]*'

aosp_app_take() {
    grep -E '^(com/android/internal/app/ToolbarActionBar([$].*)?|android/content/BroadcastReceiver([$].*)?|android/content/(ContentProviderNative|ContentProviderProxy|IContentProvider|IIntentSender|IIntentReceiver)([$].*)?|android/os/(ICancellationSignal|RemoteCallback|IRemoteCallback)([$].*)?|android/app/servertransaction/.*|android/app/ActivityManager[$]TaskDescription([$].*)?|android/app/(ActionBar|ActivityThread|ActivityThreadInternal|ClientTransactionHandler|ConfigurationController|Activity|ActivityClient|ActivityTaskManager|Instrumentation|ContextImpl|ReceiverRestrictedContext|LoadedApk|Application|ResourcesManager|IActivityManager|IActivityTaskManager|IActivityClientController|IApplicationThread|IAppTask|IServiceConnection|IIntentReceiver|IInstrumentationWatcher|IUiAutomationConnection|ProfilerInfo|ResultInfo|ActivityTransitionState|ActivityTransitionCoordinator|EnterTransitionCoordinator|ExitTransitionCoordinator|SharedElementCallback|Fragment|FragmentController|FragmentHostCallback|FragmentContainer|FragmentManager|FragmentManagerImpl|FragmentManagerState|FragmentManagerNonConfig|FragmentState|FragmentTransaction|FragmentTransition|FragmentBreadCrumbs|BackStackRecord|BackStackState|LoaderManager|LoaderManagerImpl|DialogFragment|ListFragment|ListActivity|ExpandableListActivity|AliasActivity|LauncherActivity|ActivityGroup|LocalActivityManager|TabActivity|ActivityOptions|ComponentOptions|Service|IntentService|ServiceStartArgs|TaskStackBuilder|VoiceInteractor|DirectAction|PictureInPictureParams|PictureInPictureUiState)([$].*)?)\.class$' \
        "$1"
    grep -E "^($PLATFORM_TAKE)\\.class\$" "$1"
    grep -E "^($PARSED_TAKE)([$].*)?\\.class\$" "$1"
    grep -E "^($DATA_TAKE)([$].*)?\\.class\$" "$1"
    grep -E "^($PARSER_TAKE)\\.class\$" "$1"
}
