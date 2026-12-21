import java.security.spec.KeySpec;
import java.util.Base64;
import javax.crypto.*;
import javax.crypto.spec.*;
public class CryptoTest {
  static final int ITER=60000,KEYLEN=256,IV=12,TAG=128;
  static SecretKey key(char[] pin,byte[] salt) throws Exception{
    KeySpec s=new PBEKeySpec(pin,salt,ITER,KEYLEN);
    byte[] k=SecretKeyFactory.getInstance("PBKDF2WithHmacSHA256").generateSecret(s).getEncoded();
    return new SecretKeySpec(k,"AES");
  }
  static String enc(SecretKey k,String p) throws Exception{
    byte[] iv=new byte[IV]; new java.security.SecureRandom().nextBytes(iv);
    Cipher c=Cipher.getInstance("AES/GCM/NoPadding"); c.init(Cipher.ENCRYPT_MODE,k,new GCMParameterSpec(TAG,iv));
    byte[] ct=c.doFinal(p.getBytes("UTF-8")); byte[] o=new byte[IV+ct.length];
    System.arraycopy(iv,0,o,0,IV); System.arraycopy(ct,0,o,IV,ct.length);
    return Base64.getEncoder().encodeToString(o);
  }
  static String dec(SecretKey k,String b) throws Exception{
    byte[] in=Base64.getDecoder().decode(b); byte[] iv=new byte[IV]; System.arraycopy(in,0,iv,0,IV);
    Cipher c=Cipher.getInstance("AES/GCM/NoPadding"); c.init(Cipher.DECRYPT_MODE,k,new GCMParameterSpec(TAG,iv));
    return new String(c.doFinal(in,IV,in.length-IV),"UTF-8");
  }
  public static void main(String[] a) throws Exception{
    byte[] salt=new byte[16]; new java.security.SecureRandom().nextBytes(salt);
    SecretKey k=key("1234".toCharArray(),salt);
    String blob=enc(k,"AMINE-OS-VAULT-OK");
    if(!dec(k,blob).equals("AMINE-OS-VAULT-OK")) throw new AssertionError("roundtrip FAIL");
    System.out.println("roundtrip OK");
    // wrong pin must fail
    SecretKey w=key("9999".toCharArray(),salt);
    boolean failed=false; try{ dec(w,blob);}catch(Exception e){failed=true;}
    if(!failed) throw new AssertionError("wrong-key should fail");
    System.out.println("wrong-key rejected OK");
    // tamper must fail (GCM)
    byte[] raw=Base64.getDecoder().decode(blob); raw[raw.length-1]^=1;
    boolean t=false; try{ dec(k,Base64.getEncoder().encodeToString(raw));}catch(Exception e){t=true;}
    if(!t) throw new AssertionError("tamper should fail");
    System.out.println("tamper rejected OK");
    System.out.println("ALL PASS");
  }
}
