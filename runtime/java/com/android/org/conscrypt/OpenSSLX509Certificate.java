package com.android.org.conscrypt;

import java.io.ByteArrayInputStream;
import java.io.InputStream;
import java.math.BigInteger;
import java.security.InvalidKeyException;
import java.security.NoSuchAlgorithmException;
import java.security.NoSuchProviderException;
import java.security.Principal;
import java.security.Provider;
import java.security.PublicKey;
import java.security.SignatureException;
import java.security.cert.Certificate;
import java.security.cert.CertificateEncodingException;
import java.security.cert.CertificateException;
import java.security.cert.CertificateExpiredException;
import java.security.cert.CertificateFactory;
import java.security.cert.CertificateNotYetValidException;
import java.security.cert.CertificateParsingException;
import java.security.cert.X509Certificate;
import java.util.Collection;
import java.util.Date;
import java.util.List;
import java.util.Set;
import javax.security.auth.x500.X500Principal;

/**
 * Win.apk: the platform's X.509 certificate class (AOSP's external/conscrypt, relocated under
 * com.android.org.conscrypt on every device's boot class path, like SSLParametersImpl beside
 * it). Code that checks the platform's classes loads it by name and reads its methods: ITSME's
 * start does Class.forName on it and getDeclaredMethods, and a ClassNotFoundException there ended
 * the app (GitHub #359). Here it is a certificate parsed by the JDK's X.509 factory, with
 * Conscrypt's public factories; the platform's CertificateFactory still makes the JDK's own
 * certificates, so no certificate an app is handed is of this class unless it makes one.
 */
public final class OpenSSLX509Certificate extends X509Certificate {
    private static final long serialVersionUID = 1992239142393372128L;

    private final X509Certificate cert;

    private OpenSSLX509Certificate(X509Certificate cert) {
        this.cert = cert;
    }

    private static OpenSSLX509Certificate parse(InputStream in) throws ParsingException {
        try {
            return new OpenSSLX509Certificate(
                (X509Certificate) CertificateFactory.getInstance("X.509").generateCertificate(in));
        } catch (CertificateException | ClassCastException e) {
            throw new ParsingException(e);
        }
    }

    public static OpenSSLX509Certificate fromX509DerInputStream(InputStream is) throws ParsingException {
        return parse(is);
    }

    public static OpenSSLX509Certificate fromX509Der(byte[] encoded) throws CertificateEncodingException {
        try {
            return parse(new ByteArrayInputStream(encoded));
        } catch (ParsingException e) {
            throw new CertificateEncodingException(e);
        }
    }

    public static OpenSSLX509Certificate fromX509PemInputStream(InputStream is) throws ParsingException {
        return parse(is);
    }

    public static OpenSSLX509Certificate fromCertificate(Certificate cert) throws CertificateEncodingException {
        if (cert instanceof OpenSSLX509Certificate) return (OpenSSLX509Certificate) cert;
        if (cert instanceof X509Certificate) return new OpenSSLX509Certificate((X509Certificate) cert);
        return fromX509Der(cert.getEncoded());
    }

    /** libcore's OpenSSLX509CertificateFactory.ParsingException, which these factories throw. */
    public static final class ParsingException extends Exception {
        private static final long serialVersionUID = 8390802697728301325L;

        public ParsingException(String message) { super(message); }
        public ParsingException(Exception cause) { super(cause); }
        public ParsingException(String message, Exception cause) { super(message, cause); }
    }

    @Override public void checkValidity() throws CertificateExpiredException, CertificateNotYetValidException {
        cert.checkValidity();
    }

    @Override public void checkValidity(Date date)
            throws CertificateExpiredException, CertificateNotYetValidException {
        cert.checkValidity(date);
    }

    @Override public int getVersion() { return cert.getVersion(); }
    @Override public BigInteger getSerialNumber() { return cert.getSerialNumber(); }
    @Override public Principal getIssuerDN() { return cert.getIssuerDN(); }
    @Override public Principal getSubjectDN() { return cert.getSubjectDN(); }
    @Override public X500Principal getIssuerX500Principal() { return cert.getIssuerX500Principal(); }
    @Override public X500Principal getSubjectX500Principal() { return cert.getSubjectX500Principal(); }
    @Override public Date getNotBefore() { return cert.getNotBefore(); }
    @Override public Date getNotAfter() { return cert.getNotAfter(); }
    @Override public byte[] getTBSCertificate() throws CertificateEncodingException { return cert.getTBSCertificate(); }
    @Override public byte[] getSignature() { return cert.getSignature(); }
    @Override public String getSigAlgName() { return cert.getSigAlgName(); }
    @Override public String getSigAlgOID() { return cert.getSigAlgOID(); }
    @Override public byte[] getSigAlgParams() { return cert.getSigAlgParams(); }
    @Override public boolean[] getIssuerUniqueID() { return cert.getIssuerUniqueID(); }
    @Override public boolean[] getSubjectUniqueID() { return cert.getSubjectUniqueID(); }
    @Override public boolean[] getKeyUsage() { return cert.getKeyUsage(); }
    @Override public List<String> getExtendedKeyUsage() throws CertificateParsingException {
        return cert.getExtendedKeyUsage();
    }
    @Override public int getBasicConstraints() { return cert.getBasicConstraints(); }
    @Override public Collection<List<?>> getSubjectAlternativeNames() throws CertificateParsingException {
        return cert.getSubjectAlternativeNames();
    }
    @Override public Collection<List<?>> getIssuerAlternativeNames() throws CertificateParsingException {
        return cert.getIssuerAlternativeNames();
    }
    @Override public byte[] getEncoded() throws CertificateEncodingException { return cert.getEncoded(); }
    @Override public PublicKey getPublicKey() { return cert.getPublicKey(); }
    @Override public boolean hasUnsupportedCriticalExtension() { return cert.hasUnsupportedCriticalExtension(); }
    @Override public Set<String> getCriticalExtensionOIDs() { return cert.getCriticalExtensionOIDs(); }
    @Override public Set<String> getNonCriticalExtensionOIDs() { return cert.getNonCriticalExtensionOIDs(); }
    @Override public byte[] getExtensionValue(String oid) { return cert.getExtensionValue(oid); }

    @Override public void verify(PublicKey key) throws CertificateException, NoSuchAlgorithmException,
            InvalidKeyException, NoSuchProviderException, SignatureException {
        cert.verify(key);
    }

    @Override public void verify(PublicKey key, String sigProvider) throws CertificateException,
            NoSuchAlgorithmException, InvalidKeyException, NoSuchProviderException, SignatureException {
        cert.verify(key, sigProvider);
    }

    @Override public void verify(PublicKey key, Provider sigProvider) throws CertificateException,
            NoSuchAlgorithmException, InvalidKeyException, SignatureException {
        cert.verify(key, sigProvider);
    }

    @Override public String toString() { return cert.toString(); }
}
