// android.system.OsConstants — symbolic POSIX errno + mode bits. AOSP:
//   https://cs.android.com/android/platform/superproject/main/+/main:libcore/luni/src/main/java/android/system/OsConstants.java
// Every constant AOSP 14 has, with Linux's (Bionic's x86_64) values, which are
// host-independent.
package android.system;

public final class OsConstants {
    private OsConstants() {}

    // errno
    public static final int EPERM   = 1;
    public static final int ENOENT  = 2;
    public static final int EIO     = 5;
    public static final int EACCES  = 13;
    public static final int EEXIST  = 17;
    public static final int ENOTDIR = 20;
    public static final int EISDIR  = 21;
    public static final int EINVAL  = 22;
    public static final int ENOSPC  = 28;

    // open(2) flags. AOSP's OsConstants exposes the *bionic* O_* values (its
    // native initConstants() reads them straight from bionic's fcntl.h), so an
    // app reads these and passes them to Os.open, which translates them to
    // Darwin's before open(2) (see runtime/src/native_os.cpp NativeOs_open).
    // Values: aosp-mirror/platform_bionic libc/kernel/uapi/asm-generic/fcntl.h
    // (aarch64 uses the asm-generic set). Instagram's InstagramAppShell
    // .attachBaseContext reads O_RDONLY very early; without the field the
    // NoSuchFieldError aborts attachBaseContext, so SoLoader/NativeLoader.init
    // never runs and the entire app DI (IgSessionManager, IgExecutor) cascades.
    public static final int O_ACCMODE   = 00000003;
    public static final int O_RDONLY    = 00000000;
    public static final int O_WRONLY    = 00000001;
    public static final int O_RDWR      = 00000002;
    public static final int O_CREAT     = 00000100;
    public static final int O_EXCL      = 00000200;
    public static final int O_NOCTTY    = 00000400;
    public static final int O_TRUNC     = 00001000;
    public static final int O_APPEND    = 00002000;
    public static final int O_NONBLOCK  = 00004000;
    public static final int O_DSYNC     = 00010000;
    public static final int O_DIRECT    = 00040000;
    public static final int O_LARGEFILE = 00100000;
    public static final int O_DIRECTORY = 00200000;
    public static final int O_NOFOLLOW  = 00400000;
    public static final int O_CLOEXEC   = 02000000;
    public static final int O_SYNC      = 04010000; // __O_SYNC | O_DSYNC
    public static final int O_PATH      = 010000000;

    // st_mode masks
    public static final int S_IFMT   = 0170000;
    public static final int S_IFDIR  = 0040000;
    public static final int S_IFCHR  = 0020000;
    public static final int S_IFBLK  = 0060000;
    public static final int S_IFREG  = 0100000;
    public static final int S_IFIFO  = 0010000;
    public static final int S_IFLNK  = 0120000;
    public static final int S_IFSOCK = 0140000;
    // File-mode PERMISSION bits (Linux sys/stat.h; AOSP OsConstants exposes
    // them). The S_IF* type bits above were present but these were not, so an
    // app reading e.g. OsConstants.S_IXUSR for an Os.chmod mode threw
    // NoSuchFieldError (Google Play services does this during attachBaseContext).
    public static final int S_ISUID = 0004000;
    public static final int S_ISGID = 0002000;
    public static final int S_ISVTX = 0001000;
    public static final int S_IRWXU = 0000700;
    public static final int S_IRUSR = 0000400;
    public static final int S_IWUSR = 0000200;
    public static final int S_IXUSR = 0000100;
    public static final int S_IRWXG = 0000070;
    public static final int S_IRGRP = 0000040;
    public static final int S_IWGRP = 0000020;
    public static final int S_IXGRP = 0000010;
    public static final int S_IRWXO = 0000007;
    public static final int S_IROTH = 0000004;
    public static final int S_IWOTH = 0000002;
    public static final int S_IXOTH = 0000001;

    // mode helpers used by F-Droid's StorageUtils
    public static boolean S_ISDIR (int mode) { return (mode & S_IFMT) == S_IFDIR;  }
    public static boolean S_ISCHR (int mode) { return (mode & S_IFMT) == S_IFCHR;  }
    public static boolean S_ISBLK (int mode) { return (mode & S_IFMT) == S_IFBLK;  }
    public static boolean S_ISREG (int mode) { return (mode & S_IFMT) == S_IFREG;  }
    public static boolean S_ISFIFO(int mode) { return (mode & S_IFMT) == S_IFIFO;  }
    public static boolean S_ISLNK (int mode) { return (mode & S_IFMT) == S_IFLNK;  }
    public static boolean S_ISSOCK(int mode) { return (mode & S_IFMT) == S_IFSOCK; }

    public static final int SEEK_SET = 0;
    public static final int SEEK_CUR = 1;
    public static final int SEEK_END = 2;

    // prctl(2) options (Linux asm-generic/prctl.h). AOSP's OsConstants exposes
    // these and Os.prctl wraps the syscall. Google Play services' Application
    // reads PR_SET_DUMPABLE in its constructor (Os.prctl(PR_SET_DUMPABLE, 1,...)
    // to enable native stack-dump capture); the value must exist or the field
    // access throws NoSuchFieldError (an Error, so its catch(Exception) does not
    // save it). Values are the stable Linux constants.
    public static final int PR_SET_DUMPABLE = 4;
    public static final int PR_GET_DUMPABLE = 3;

    public static final int _SC_CLK_TCK = 6;
    public static final int _SC_PAGE_SIZE = 40;
    public static final int _SC_PAGESIZE = 39;
    public static final int _SC_NPROCESSORS_CONF = 96;
    public static final int _SC_NPROCESSORS_ONLN = 97;
    public static final int ENOSYS = 38;
    public static final int EOPNOTSUPP = 95;
    public static final int EBADF = 9;
    // The rest of Linux's errno values (asm-generic/errno-base.h and errno.h), which AOSP has every
    // one of: code that tells one failure from another names them (EAGAIN, EINTR, EPIPE,
    // ECONNREFUSED, EROFS), and a missing one was a NoSuchFieldError where it was reached.
    public static final int ESRCH = 3, EINTR = 4, ENXIO = 6, E2BIG = 7, ENOEXEC = 8, ECHILD = 10, EAGAIN = 11,
            ENOMEM = 12, EFAULT = 14, EBUSY = 16, EXDEV = 18, ENODEV = 19, ENFILE = 23, EMFILE = 24, ENOTTY = 25,
            ETXTBSY = 26, EFBIG = 27, ESPIPE = 29, EROFS = 30, EMLINK = 31, EPIPE = 32, EDOM = 33, ERANGE = 34,
            EDEADLK = 35, ENAMETOOLONG = 36, ENOLCK = 37, ENOTEMPTY = 39, ELOOP = 40, ENOMSG = 42, EIDRM = 43,
            ENOSTR = 60, ENODATA = 61, ETIME = 62, ENOSR = 63, ENONET = 64, ENOLINK = 67, EPROTO = 71,
            EMULTIHOP = 72, EBADMSG = 74, EOVERFLOW = 75, EILSEQ = 84, EUSERS = 87, ENOTSOCK = 88,
            EDESTADDRREQ = 89, EMSGSIZE = 90, EPROTOTYPE = 91, ENOPROTOOPT = 92, EPROTONOSUPPORT = 93,
            ESOCKTNOSUPPORT = 94, EPFNOSUPPORT = 96, EAFNOSUPPORT = 97, EADDRINUSE = 98, EADDRNOTAVAIL = 99,
            ENETDOWN = 100, ENETUNREACH = 101, ENETRESET = 102, ECONNABORTED = 103, ECONNRESET = 104,
            ENOBUFS = 105, EISCONN = 106, ENOTCONN = 107, ESHUTDOWN = 108, ETIMEDOUT = 110, ECONNREFUSED = 111,
            EHOSTDOWN = 112, EHOSTUNREACH = 113, EALREADY = 114, EINPROGRESS = 115, ESTALE = 116, EDQUOT = 122,
            ECANCELED = 125, EOWNERDEAD = 130, ENOTRECOVERABLE = 131;
    public static final int EWOULDBLOCK = EAGAIN, ENOTSUP = EOPNOTSUPP;
    // rtnetlink's address scopes (RouteInfo, LinkAddress.getScope()).
    public static final int RT_SCOPE_UNIVERSE = 0, RT_SCOPE_SITE = 200, RT_SCOPE_LINK = 253, RT_SCOPE_HOST = 254,
            RT_SCOPE_NOWHERE = 255;

    // mmap(2) protections and the one signal apps name (Os.kill(pid, SIGKILL)):
    // Linux's values, as every constant here.
    public static final int PROT_NONE = 0;
    public static final int PROT_READ = 1;
    public static final int PROT_WRITE = 2;
    public static final int PROT_EXEC = 4;
    public static final int SIGKILL = 9;

    // The rest of AOSP's constants, computed from Bionic's own headers (AOSP 14, x86_64). A device sets
    // them at run time, so an app's code reads the field, and a missing one was a NoSuchFieldError.
    // Sockets: families, types, protocols, options, address lookup and interfaces.
    public static final int AF_INET = 2, AF_INET6 = 10, AF_NETLINK = 16, AF_PACKET = 17, AF_UNIX = 1, AF_UNSPEC = 0,
            AF_VSOCK = 40, AI_ADDRCONFIG = 1024, AI_ALL = 256, AI_CANONNAME = 2, AI_NUMERICHOST = 4,
            AI_NUMERICSERV = 8, AI_PASSIVE = 1, AI_V4MAPPED = 2048, ARPHRD_ETHER = 1, ARPHRD_LOOPBACK = 772,
            EAI_AGAIN = 2, EAI_BADFLAGS = 3, EAI_FAIL = 4, EAI_FAMILY = 5, EAI_MEMORY = 6, EAI_NODATA = 7,
            EAI_NONAME = 8, EAI_OVERFLOW = 14, EAI_SERVICE = 9, EAI_SOCKTYPE = 10, EAI_SYSTEM = 11, ETH_P_ALL = 3,
            ETH_P_ARP = 2054, ETH_P_IP = 2048, ETH_P_IPV6 = 34525, ICMP6_ECHO_REPLY = 129, ICMP6_ECHO_REQUEST = 128,
            ICMP_ECHO = 8, ICMP_ECHOREPLY = 0, IFA_F_DADFAILED = 8, IFA_F_DEPRECATED = 32, IFA_F_HOMEADDRESS = 16,
            IFA_F_MANAGETEMPADDR = 256, IFA_F_NODAD = 2, IFA_F_NOPREFIXROUTE = 512, IFA_F_OPTIMISTIC = 4,
            IFA_F_PERMANENT = 128, IFA_F_SECONDARY = 1, IFA_F_TEMPORARY = 1, IFA_F_TENTATIVE = 64,
            IFF_ALLMULTI = 512, IFF_AUTOMEDIA = 16384, IFF_BROADCAST = 2, IFF_DEBUG = 4, IFF_DYNAMIC = 32768,
            IFF_LOOPBACK = 8, IFF_MASTER = 1024, IFF_MULTICAST = 4096, IFF_NOARP = 128, IFF_NOTRAILERS = 32,
            IFF_POINTOPOINT = 16, IFF_PORTSEL = 8192, IFF_PROMISC = 256, IFF_RUNNING = 64, IFF_SLAVE = 2048,
            IFF_UP = 1, IPPROTO_ICMP = 1, IPPROTO_ICMPV6 = 58, IPPROTO_IP = 0, IPPROTO_IPV6 = 41, IPPROTO_RAW = 255,
            IPPROTO_TCP = 6, IPPROTO_UDP = 17, IPV6_CHECKSUM = 7, IPV6_MULTICAST_HOPS = 18, IPV6_MULTICAST_IF = 17,
            IPV6_MULTICAST_LOOP = 19, IPV6_RECVDSTOPTS = 58, IPV6_RECVHOPLIMIT = 51, IPV6_RECVHOPOPTS = 53,
            IPV6_RECVPKTINFO = 49, IPV6_RECVRTHDR = 56, IPV6_RECVTCLASS = 66, IPV6_TCLASS = 67,
            IPV6_UNICAST_HOPS = 16, IPV6_V6ONLY = 26, IP_MULTICAST_ALL = 49, IP_MULTICAST_IF = 32,
            IP_MULTICAST_LOOP = 34, IP_MULTICAST_TTL = 33, IP_RECVTOS = 13, IP_TOS = 1, IP_TTL = 2,
            MCAST_BLOCK_SOURCE = 43, MCAST_JOIN_GROUP = 42, MCAST_JOIN_SOURCE_GROUP = 46, MCAST_LEAVE_GROUP = 45,
            MCAST_LEAVE_SOURCE_GROUP = 47, MCAST_UNBLOCK_SOURCE = 44, MSG_CTRUNC = 8, MSG_DONTROUTE = 4,
            MSG_EOR = 128, MSG_OOB = 1, MSG_PEEK = 2, MSG_TRUNC = 32, MSG_WAITALL = 256, NETLINK_INET_DIAG = 4,
            NETLINK_NETFILTER = 12, NETLINK_ROUTE = 0, NI_DGRAM = 16, NI_NAMEREQD = 4, NI_NOFQDN = 1,
            NI_NUMERICHOST = 2, NI_NUMERICSERV = 8, RTMGRP_IPV4_IFADDR = 16, RTMGRP_IPV4_MROUTE = 32,
            RTMGRP_IPV4_ROUTE = 64, RTMGRP_IPV4_RULE = 128, RTMGRP_IPV6_IFADDR = 256, RTMGRP_IPV6_IFINFO = 2048,
            RTMGRP_IPV6_MROUTE = 512, RTMGRP_IPV6_PREFIX = 131072, RTMGRP_IPV6_ROUTE = 1024, RTMGRP_LINK = 1,
            RTMGRP_NEIGH = 4, RTMGRP_NOTIFY = 2, RTMGRP_TC = 8, SHUT_RD = 0, SHUT_RDWR = 2, SHUT_WR = 1,
            SIOCGIFADDR = 35093, SIOCGIFBRDADDR = 35097, SIOCGIFDSTADDR = 35095, SIOCGIFNETMASK = 35099,
            SOCK_CLOEXEC = 524288, SOCK_DGRAM = 2, SOCK_NONBLOCK = 2048, SOCK_RAW = 3, SOCK_SEQPACKET = 5,
            SOCK_STREAM = 1, SOL_SOCKET = 1, SOL_UDP = 17, SO_BINDTODEVICE = 25, SO_BROADCAST = 6, SO_DEBUG = 1,
            SO_DOMAIN = 39, SO_DONTROUTE = 5, SO_ERROR = 4, SO_KEEPALIVE = 9, SO_LINGER = 13, SO_OOBINLINE = 10,
            SO_PASSCRED = 16, SO_PEERCRED = 17, SO_PROTOCOL = 38, SO_RCVBUF = 8, SO_RCVLOWAT = 18, SO_RCVTIMEO = 20,
            SO_REUSEADDR = 2, SO_SNDBUF = 7, SO_SNDLOWAT = 19, SO_SNDTIMEO = 21, SO_TYPE = 3, TCP_NODELAY = 1,
            TCP_USER_TIMEOUT = 18, UDP_ENCAP = 100, UDP_ENCAP_ESPINUDP = 2, UDP_ENCAP_ESPINUDP_NON_IKE = 1,
            UDP_GRO = 104, UDP_SEGMENT = 103, UNIX_PATH_MAX = 108, VMADDR_CID_ANY = -1, VMADDR_CID_HOST = 2,
            VMADDR_CID_LOCAL = 1, VMADDR_PORT_ANY = -1;
    // Files: fcntl(2), access(2), poll(2), extended attributes and ioctls.
    public static final int FD_CLOEXEC = 1, FIONREAD = 21531, TIOCOUTQ = 21521, F_DUPFD = 0, F_DUPFD_CLOEXEC = 1030,
            F_GETFD = 1,
            F_GETFL = 3, F_GETLK = 5, F_GETLK64 = 5, F_GETOWN = 9, F_OK = 0, F_RDLCK = 0, F_SETFD = 2, F_SETFL = 4,
            F_SETLK = 6, F_SETLK64 = 6, F_SETLKW = 7, F_SETLKW64 = 7, F_SETOWN = 8, F_UNLCK = 2, F_WRLCK = 1,
            POLLERR = 8, POLLHUP = 16, POLLIN = 1, POLLNVAL = 32, POLLOUT = 4, POLLPRI = 2, POLLRDBAND = 128,
            POLLRDNORM = 64, POLLWRBAND = 512, POLLWRNORM = 256, R_OK = 4, SPLICE_F_MORE = 4, SPLICE_F_MOVE = 1,
            SPLICE_F_NONBLOCK = 2, ST_MANDLOCK = 64, ST_NOATIME = 1024, ST_NODEV = 4, ST_NODIRATIME = 2048,
            ST_NOEXEC = 8, ST_NOSUID = 2, ST_RDONLY = 1, ST_RELATIME = 4096, ST_SYNCHRONOUS = 16, W_OK = 2,
            XATTR_CREATE = 1, XATTR_REPLACE = 2, X_OK = 1;
    // Memory: mmap(2), mlockall(2), msync(2).
    public static final int MAP_ANONYMOUS = 32, MAP_FIXED = 16, MAP_POPULATE = 32768, MAP_PRIVATE = 2,
            MAP_SHARED = 1, MCL_CURRENT = 1, MCL_FUTURE = 2, MFD_CLOEXEC = 1, MS_ASYNC = 1, MS_INVALIDATE = 2,
            MS_SYNC = 4;
    // Processes: signals, wait(2), exit, resource limits, prctl(2), capabilities.
    public static final int CAP_AUDIT_CONTROL = 30, CAP_AUDIT_WRITE = 29, CAP_BLOCK_SUSPEND = 36, CAP_CHOWN = 0,
            CAP_DAC_OVERRIDE = 1, CAP_DAC_READ_SEARCH = 2, CAP_FOWNER = 3, CAP_FSETID = 4, CAP_IPC_LOCK = 14,
            CAP_IPC_OWNER = 15, CAP_KILL = 5, CAP_LAST_CAP = 40, CAP_LEASE = 28, CAP_LINUX_IMMUTABLE = 9,
            CAP_MAC_ADMIN = 33, CAP_MAC_OVERRIDE = 32, CAP_MKNOD = 27, CAP_NET_ADMIN = 12, CAP_NET_BIND_SERVICE = 10,
            CAP_NET_BROADCAST = 11, CAP_NET_RAW = 13, CAP_SETFCAP = 31, CAP_SETGID = 6, CAP_SETPCAP = 8,
            CAP_SETUID = 7, CAP_SYSLOG = 34, CAP_SYS_ADMIN = 21, CAP_SYS_BOOT = 22, CAP_SYS_CHROOT = 18,
            CAP_SYS_MODULE = 16, CAP_SYS_NICE = 23, CAP_SYS_PACCT = 20, CAP_SYS_PTRACE = 19, CAP_SYS_RAWIO = 17,
            CAP_SYS_RESOURCE = 24, CAP_SYS_TIME = 25, CAP_SYS_TTY_CONFIG = 26, CAP_WAKE_ALARM = 35, EXIT_FAILURE = 1,
            EXIT_SUCCESS = 0, PR_CAP_AMBIENT = 47, PR_CAP_AMBIENT_RAISE = 2, PR_SET_NO_NEW_PRIVS = 38,
            RLIMIT_NOFILE = 7, SIGABRT = 6, SIGALRM = 14, SIGBUS = 7, SIGCHLD = 17, SIGCONT = 18, SIGFPE = 8,
            SIGHUP = 1, SIGILL = 4, SIGINT = 2, SIGIO = 29, SIGPIPE = 13, SIGPROF = 27, SIGPWR = 30, SIGQUIT = 3,
            SIGRTMAX = 64, SIGRTMIN = 41, SIGSEGV = 11, SIGSTKFLT = 16, SIGSTOP = 19, SIGSYS = 31, SIGTERM = 15,
            SIGTRAP = 5, SIGTSTP = 20, SIGTTIN = 21, SIGTTOU = 22, SIGURG = 23, SIGUSR1 = 10, SIGUSR2 = 12,
            SIGVTALRM = 26, SIGWINCH = 28, SIGXCPU = 24, SIGXFSZ = 25, WCONTINUED = 8, WEXITED = 4, WNOHANG = 1,
            WNOWAIT = 16777216, WSTOPPED = 2, WUNTRACED = 2, _LINUX_CAPABILITY_VERSION_3 = 537396514;
    // Standard descriptors.
    public static final int STDERR_FILENO = 2, STDIN_FILENO = 0, STDOUT_FILENO = 1;
    // sysconf(3) names, Bionic's.
    public static final int _SC_2_CHAR_TERM = 16, _SC_2_C_BIND = 13, _SC_2_C_DEV = 14, _SC_2_C_VERSION = 15,
            _SC_2_FORT_DEV = 17, _SC_2_FORT_RUN = 18, _SC_2_LOCALEDEF = 19, _SC_2_SW_DEV = 20, _SC_2_UPE = 21,
            _SC_2_VERSION = 22, _SC_AIO_LISTIO_MAX = 46, _SC_AIO_MAX = 47, _SC_AIO_PRIO_DELTA_MAX = 48,
            _SC_ARG_MAX = 0, _SC_ASYNCHRONOUS_IO = 57, _SC_ATEXIT_MAX = 37, _SC_AVPHYS_PAGES = 99,
            _SC_BC_BASE_MAX = 1, _SC_BC_DIM_MAX = 2, _SC_BC_SCALE_MAX = 3, _SC_BC_STRING_MAX = 4, _SC_CHILD_MAX = 5,
            _SC_COLL_WEIGHTS_MAX = 7, _SC_DELAYTIMER_MAX = 49, _SC_EXPR_NEST_MAX = 8, _SC_FSYNC = 58,
            _SC_GETGR_R_SIZE_MAX = 71, _SC_GETPW_R_SIZE_MAX = 72, _SC_IOV_MAX = 38, _SC_JOB_CONTROL = 23,
            _SC_LINE_MAX = 9, _SC_LOGIN_NAME_MAX = 73, _SC_MAPPED_FILES = 59, _SC_MEMLOCK = 60,
            _SC_MEMLOCK_RANGE = 61, _SC_MEMORY_PROTECTION = 62, _SC_MESSAGE_PASSING = 63, _SC_MQ_OPEN_MAX = 50,
            _SC_MQ_PRIO_MAX = 51, _SC_NGROUPS_MAX = 10, _SC_OPEN_MAX = 11, _SC_PASS_MAX = 12, _SC_PHYS_PAGES = 98,
            _SC_PRIORITIZED_IO = 64, _SC_PRIORITY_SCHEDULING = 65, _SC_REALTIME_SIGNALS = 66, _SC_RE_DUP_MAX = 26,
            _SC_RTSIG_MAX = 52, _SC_SAVED_IDS = 24, _SC_SEMAPHORES = 67, _SC_SEM_NSEMS_MAX = 53,
            _SC_SEM_VALUE_MAX = 54, _SC_SHARED_MEMORY_OBJECTS = 68, _SC_SIGQUEUE_MAX = 55, _SC_STREAM_MAX = 27,
            _SC_SYNCHRONIZED_IO = 69, _SC_THREADS = 79, _SC_THREAD_ATTR_STACKADDR = 80,
            _SC_THREAD_ATTR_STACKSIZE = 81, _SC_THREAD_DESTRUCTOR_ITERATIONS = 74, _SC_THREAD_KEYS_MAX = 75,
            _SC_THREAD_PRIORITY_SCHEDULING = 82, _SC_THREAD_PRIO_INHERIT = 83, _SC_THREAD_PRIO_PROTECT = 84,
            _SC_THREAD_SAFE_FUNCTIONS = 85, _SC_THREAD_STACK_MIN = 76, _SC_THREAD_THREADS_MAX = 77, _SC_TIMERS = 70,
            _SC_TIMER_MAX = 56, _SC_TTY_NAME_MAX = 78, _SC_TZNAME_MAX = 28, _SC_VERSION = 25,
            _SC_XBS5_ILP32_OFF32 = 42, _SC_XBS5_ILP32_OFFBIG = 43, _SC_XBS5_LP64_OFF64 = 44,
            _SC_XBS5_LPBIG_OFFBIG = 45, _SC_XOPEN_CRYPT = 29, _SC_XOPEN_ENH_I18N = 30, _SC_XOPEN_LEGACY = 36,
            _SC_XOPEN_REALTIME = 34, _SC_XOPEN_REALTIME_THREADS = 35, _SC_XOPEN_SHM = 31, _SC_XOPEN_UNIX = 41,
            _SC_XOPEN_VERSION = 32, _SC_XOPEN_XCU_VERSION = 33;

    /** The macros of sys/wait.h and linux/capability.h, as Bionic defines them. */
    public static int WEXITSTATUS(int status) { return (status & 0xff00) >> 8; }
    public static boolean WCOREDUMP(int status) { return (status & 0x80) != 0; }
    public static int WTERMSIG(int status) { return status & 0x7f; }
    public static int WSTOPSIG(int status) { return WEXITSTATUS(status); }
    public static boolean WIFEXITED(int status) { return WTERMSIG(status) == 0; }
    public static boolean WIFSTOPPED(int status) { return WTERMSIG(status) == 0x7f; }
    public static boolean WIFSIGNALED(int status) { return WTERMSIG(status + 1) >= 2; }
    public static int CAP_TO_INDEX(int x) { return x >>> 5; }
    public static int CAP_TO_MASK(int x) { return 1 << (x & 31); }

    /** AOSP gaiName(int): the name of a getaddrinfo(3) error, or null. */
    public static String gaiName(int error) {
        switch (error) {
            case EAI_AGAIN: return "EAI_AGAIN";
            case EAI_BADFLAGS: return "EAI_BADFLAGS";
            case EAI_FAIL: return "EAI_FAIL";
            case EAI_FAMILY: return "EAI_FAMILY";
            case EAI_MEMORY: return "EAI_MEMORY";
            case EAI_NODATA: return "EAI_NODATA";
            case EAI_NONAME: return "EAI_NONAME";
            case EAI_OVERFLOW: return "EAI_OVERFLOW";
            case EAI_SERVICE: return "EAI_SERVICE";
            case EAI_SOCKTYPE: return "EAI_SOCKTYPE";
            case EAI_SYSTEM: return "EAI_SYSTEM";
            default: return null;
        }
    }

    /** AOSP errnoName(int): the name of an errno value ("ENOENT"), or null for
     *  one it has no constant for. AOSP's list, with Linux's numbers; where two
     *  names share a number (EOPNOTSUPP/ENOTSUP, EWOULDBLOCK/EAGAIN) it is the
     *  one AOSP's chain of ifs reaches first. */
    public static String errnoName(int errno) {
        switch (errno) {
            case 1: return "EPERM";
            case 2: return "ENOENT";
            case 3: return "ESRCH";
            case 4: return "EINTR";
            case 5: return "EIO";
            case 6: return "ENXIO";
            case 7: return "E2BIG";
            case 8: return "ENOEXEC";
            case 9: return "EBADF";
            case 10: return "ECHILD";
            case 11: return "EAGAIN";
            case 12: return "ENOMEM";
            case 13: return "EACCES";
            case 14: return "EFAULT";
            case 16: return "EBUSY";
            case 17: return "EEXIST";
            case 18: return "EXDEV";
            case 19: return "ENODEV";
            case 20: return "ENOTDIR";
            case 21: return "EISDIR";
            case 22: return "EINVAL";
            case 23: return "ENFILE";
            case 24: return "EMFILE";
            case 25: return "ENOTTY";
            case 26: return "ETXTBSY";
            case 27: return "EFBIG";
            case 28: return "ENOSPC";
            case 29: return "ESPIPE";
            case 30: return "EROFS";
            case 31: return "EMLINK";
            case 32: return "EPIPE";
            case 33: return "EDOM";
            case 34: return "ERANGE";
            case 35: return "EDEADLK";
            case 36: return "ENAMETOOLONG";
            case 37: return "ENOLCK";
            case 38: return "ENOSYS";
            case 39: return "ENOTEMPTY";
            case 40: return "ELOOP";
            case 42: return "ENOMSG";
            case 43: return "EIDRM";
            case 60: return "ENOSTR";
            case 61: return "ENODATA";
            case 62: return "ETIME";
            case 63: return "ENOSR";
            case 64: return "ENONET";
            case 67: return "ENOLINK";
            case 71: return "EPROTO";
            case 72: return "EMULTIHOP";
            case 74: return "EBADMSG";
            case 75: return "EOVERFLOW";
            case 84: return "EILSEQ";
            case 88: return "ENOTSOCK";
            case 89: return "EDESTADDRREQ";
            case 90: return "EMSGSIZE";
            case 91: return "EPROTOTYPE";
            case 92: return "ENOPROTOOPT";
            case 93: return "EPROTONOSUPPORT";
            case 95: return "ENOTSUP";
            case 97: return "EAFNOSUPPORT";
            case 98: return "EADDRINUSE";
            case 99: return "EADDRNOTAVAIL";
            case 100: return "ENETDOWN";
            case 101: return "ENETUNREACH";
            case 102: return "ENETRESET";
            case 103: return "ECONNABORTED";
            case 104: return "ECONNRESET";
            case 105: return "ENOBUFS";
            case 106: return "EISCONN";
            case 107: return "ENOTCONN";
            case 110: return "ETIMEDOUT";
            case 111: return "ECONNREFUSED";
            case 113: return "EHOSTUNREACH";
            case 114: return "EALREADY";
            case 115: return "EINPROGRESS";
            case 116: return "ESTALE";
            case 122: return "EDQUOT";
            case 125: return "ECANCELED";
            default: return null;
        }
    }
}
