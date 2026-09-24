//-----------------------------------------------
// DistanceJoint3D.cpp
// 制作日：2026/02/26
// 制作者：安田晴人
//-----------------------------------------------
#include <cmath>
#include <algorithm>

#include "physics/joint/DistanceJoint3D.h"
#include "physics/RigidBody.h"
#include "entity/GameObject.h"

//-----------------------------------------------
// ローカルアンカーをワールド空間に変換
//-----------------------------------------------
static VECTOR3 CalcArmWorld(const TRANSFORM* t, const VECTOR3& local_anchor)
{
	const VECTOR3 sca = t->GetSca();
	VECTOR3 scaled_local = VECTOR3(local_anchor.x * sca.x, local_anchor.y * sca.y, local_anchor.z * sca.z);

	const MATRIX3x3 rot = t->GetRot().ToMatrix3x3();
	return rot.MultiplyVector(scaled_local);
}

//-----------------------------------------------
// デフォルトコンストラクタ
//-----------------------------------------------
DISTANCE_JOINT_3D::DISTANCE_JOINT_3D(RIGID_BODY* a, RIGID_BODY* b) : m_rb_a(a), m_rb_b(b){}

//-----------------------------------------------
// ワールド空間のアンカーをローカル空間に変換して保存
//-----------------------------------------------
void DISTANCE_JOINT_3D::SetAnchorsWorld(const VECTOR3& anchor_a, const VECTOR3& anchor_b)
{
	if (!m_rb_a || !m_rb_b)
	{// nullチェック
		return;
	}

	TRANSFORM* ta = m_rb_a->GetOwner()->GetTransform();
	TRANSFORM* tb = m_rb_b->GetOwner()->GetTransform();

	if (!ta || !tb)
	{// nullチェック
		return;
	}

	m_local_anchor_a = ta->InverseTransformPoint(anchor_a);
	m_local_anchor_b = tb->InverseTransformPoint(anchor_b);
}

//-----------------------------------------------
// 事前準備
//-----------------------------------------------
void DISTANCE_JOINT_3D::PreStep(float dt)
{
    if (!m_rb_a || !m_rb_b)
	{// nullチェック
        return;
    }
    if (dt <= 0.0f)
	{// 時間が無効な場合は処理しない
        return;
    }

	// 初期化
	m_side = DISTANCE_LIMIT_SIDE::NONE;

	// 逆質量と逆慣性テンソルを取得
    const float inv_mass_a = m_rb_a->GetInvMass();
    const float inv_mass_b = m_rb_b->GetInvMass();
    const MATRIX3x3& inv_inertia_a = m_rb_a->GetInvInertiaWorld();
    const MATRIX3x3& inv_inertia_b = m_rb_b->GetInvInertiaWorld();

	// ワールド空間のアンカー位置を計算
    TRANSFORM* ta = m_rb_a->GetOwner()->GetTransform();
    TRANSFORM* tb = m_rb_b->GetOwner()->GetTransform();

    const VECTOR3 pos_a = ta->GetPos();
    const VECTOR3 pos_b = tb->GetPos();

    m_ra = CalcArmWorld(ta, m_local_anchor_a);
    m_rb = CalcArmWorld(tb, m_local_anchor_b);

	// アンカー位置からのベクトルを計算
    const VECTOR3 point_a = pos_a + m_ra;
    const VECTOR3 point_b = pos_b + m_rb;

	// A->Bのベクトルと距離を計算
    VECTOR3 d = point_b - point_a;
    float dist2 = d.LengthSquared();

    const float eps2 = 1e-12f;
    float dist = 0.0f;

    if (dist2 > eps2)
	{// 距離が十分にある場合は正規化して法線を計算
        dist = std::sqrt(dist2);
        m_normal = d / dist;
    }
    else
	{// 距離が非常に小さい場合は、中心点の方向を法線とするか、前回の法線を使用
        VECTOR3 center_dir = (pos_b - pos_a);
        float c2 = center_dir.LengthSquared();

        if (c2 > eps2)
        {
            m_normal = center_dir.GetNormalized();
        }
        else
        {
            if (m_normal.LengthSquared() < 1e-6f)
                m_normal = VECTOR3(1, 0, 0);
            else
                m_normal = m_normal.GetNormalized();
        }

        dist = 0.0f;
    }

    m_normal = d / dist; // A->B

    m_active = true;
    float target = m_rest_length;

    if (m_mode == DISTANCE_LIMIT_MODE::FIXED)
	{// 常に固定距離を維持
        target = m_rest_length;
        m_active = true;
    }
    else if (m_mode == DISTANCE_LIMIT_MODE::ROPE_MAX_ONLY)
	{// 距離が最大値を超えないようにするロープモード
        if (dist <= m_max_length)
        {
            m_active = false;
        }
        else
        {
            target = m_max_length;
            m_active = true;
			m_side = DISTANCE_LIMIT_SIDE::MAX_SIDE;
        }
    }
    else
	{// 距離が最小値と最大値の範囲内にあるかをチェックするモード
        if (dist < m_min_length)
        {
            target = m_min_length;
            m_active = true;
            m_side = DISTANCE_LIMIT_SIDE::MIN_SIDE;
        }
        else if (dist > m_max_length)
        {
            target = m_max_length;
            m_active = true;
            m_side = DISTANCE_LIMIT_SIDE::MAX_SIDE;
        }
        else
        {
            m_active = false;
            m_side = DISTANCE_LIMIT_SIDE::NONE;
        }
    }

    if (!m_active)
	{// 制約がアクティブでない場合は、効果的な質量とバイアスをゼロにして終了
        m_effective_mass = 0.0f;
        m_bias = 0.0f;
        return;
    }

	// 効果的な質量を計算
    VECTOR3 ra_n = VECTOR3::Cross(m_ra, m_normal);
    VECTOR3 rb_n = VECTOR3::Cross(m_rb, m_normal);

    float k = inv_mass_a + inv_mass_b;
    k += VECTOR3::Dot(m_normal, VECTOR3::Cross(inv_inertia_a.MultiplyVector(ra_n), m_ra));
    k += VECTOR3::Dot(m_normal, VECTOR3::Cross(inv_inertia_b.MultiplyVector(rb_n), m_rb));

    m_effective_mass = (k > 1e-8f) ? (1.0f / k) : 0.0f;

	// 位置誤差に基づくバイアスを計算
    float c = dist - target;

    const float slop = 0.001f;
    if (std::fabs(c) <= slop)
    {
        m_bias = 0.0f;
        return;
    }
    c = (c > 0.0f) ? (c - slop) : (c + slop);

    const float beta = 0.20f;
    m_bias = (beta / dt) * c;
}

//-----------------------------------------------
// 速度解決
//-----------------------------------------------
void DISTANCE_JOINT_3D::SolveVelocity(float dt)
{
    if (!m_rb_a || !m_rb_b)
	{// nullチェック
        return;
    }
    if (!m_active)
	{// 制約がアクティブでない場合は処理しない
        return;
    }
    if (m_effective_mass <= 0.0f)
	{// 効果的な質量がゼロ以下の場合は処理しない
        return;
    }

	// 逆質量と逆慣性テンソルを取得
    const float inv_mass_a = m_rb_a->GetInvMass();
    const float inv_mass_b = m_rb_b->GetInvMass();
    const MATRIX3x3& inv_inertia_a = m_rb_a->GetInvInertiaWorld();
    const MATRIX3x3& inv_inertia_b = m_rb_b->GetInvInertiaWorld();

	// ワールド空間のアンカー位置を計算
    VECTOR3 linear_vel_a = m_rb_a->GetLinearVelocity();
    VECTOR3 angular_vel_a = m_rb_a->GetAngularVelocity();
    VECTOR3 linear_vel_b = m_rb_b->GetLinearVelocity();
    VECTOR3 angular_vel_b = m_rb_b->GetAngularVelocity();

    VECTOR3 point_vel_a = linear_vel_a + VECTOR3::Cross(angular_vel_a, m_ra);
    VECTOR3 point_vel_b = linear_vel_b + VECTOR3::Cross(angular_vel_b, m_rb);

	// 速度の差を法線方向に投影して、制約違反の速度を計算
    float c_dot = VECTOR3::Dot(point_vel_b - point_vel_a, m_normal);

    float lambda = -m_effective_mass * (c_dot + m_bias);

    if (m_mode == DISTANCE_LIMIT_MODE::ROPE_MAX_ONLY)
	{// ロープモードでは、距離が最大値を超える場合にのみ制約を適用し、速度の修正は引き戻す方向にのみ行う
        if (lambda > 0.0f) lambda = 0.0f;
    }
    else if (m_mode == DISTANCE_LIMIT_MODE::LIMITS_MIN_MAX)
	{// 最小最大モードでは、距離が最小値を下回る場合は引き戻す方向に、最大値を超える場合は引き戻す方向にのみ速度の修正を行う
        if (m_side == DISTANCE_LIMIT_SIDE::MAX_SIDE)
        {
            if (lambda > 0.0f) lambda = 0.0f;
        }
        else if (m_side == DISTANCE_LIMIT_SIDE::MIN_SIDE)
        {
            if (lambda < 0.0f) lambda = 0.0f;
        }
    }

	// 速度修正量を計算
    VECTOR3 impulse = m_normal * lambda;

    if (inv_mass_a > 0.0f)
    {
        m_rb_a->SetLinearVelocity(linear_vel_a + (-impulse) * inv_mass_a);
        m_rb_a->SetAngularVelocity(angular_vel_a + inv_inertia_a.MultiplyVector(VECTOR3::Cross(m_ra, -impulse)));
        m_rb_a->WakeUp();
    }
    if (inv_mass_b > 0.0f)
    {
        m_rb_b->SetLinearVelocity(linear_vel_b + impulse * inv_mass_b);
        m_rb_b->SetAngularVelocity(angular_vel_b + inv_inertia_b.MultiplyVector(VECTOR3::Cross(m_rb, impulse)));
        m_rb_b->WakeUp();
    }
}

//-----------------------------------------------
// 位置解決
//-----------------------------------------------
void DISTANCE_JOINT_3D::SolvePosition(float dt)
{
    if (!m_rb_a || !m_rb_b)
	{// nullチェック
        return;
    }
    if (dt <= 0.0f)
	{// 時間が無効な場合は処理しない
        return;
    }
    
	// ワールド空間のアンカー位置を計算
    TRANSFORM* ta = m_rb_a->GetOwner()->GetTransform();
    TRANSFORM* tb = m_rb_b->GetOwner()->GetTransform();

    const VECTOR3 pos_a = ta->GetPos();
    const VECTOR3 pos_b = tb->GetPos();

    const VECTOR3 ra = CalcArmWorld(ta, m_local_anchor_a);
    const VECTOR3 rb = CalcArmWorld(tb, m_local_anchor_b);

    const VECTOR3 point_a = pos_a + ra;
    const VECTOR3 point_b = pos_b + rb;

	// A->Bのベクトルと距離を計算
    VECTOR3 d = point_b - point_a;
    float dist2 = d.LengthSquared();

    const float eps2 = 1e-12f;
    float dist = 0.0f;

    if (dist2 > eps2)
	{// 距離が十分にある場合は正規化して法線を計算
        dist = std::sqrt(dist2);
        m_normal = d / dist;
    }
    else
	{// 距離が非常に小さい場合は、中心点の方向を法線とするか、前回の法線を使用
        VECTOR3 center_dir = (pos_b - pos_a);
        float c2 = center_dir.LengthSquared();

        if (c2 > eps2)
        {
            m_normal = center_dir.GetNormalized();
        }
        else
        {
            if (m_normal.LengthSquared() < 1e-6f)
                m_normal = VECTOR3(1, 0, 0);
            else
                m_normal = m_normal.GetNormalized();
        }

        dist = 0.0f;
    }

	// A->Bの法線を計算
    VECTOR3 n = d / dist;

    bool active = true;
    float target = m_rest_length;

    if (m_mode == DISTANCE_LIMIT_MODE::FIXED)
	{// 常に固定距離を維持
        target = m_rest_length;
        active = true;
    }
    else if (m_mode == DISTANCE_LIMIT_MODE::ROPE_MAX_ONLY)
	{// 距離が最大値を超えないようにするロープモード
        if (dist <= m_max_length) active = false;
        else { target = m_max_length; active = true; }
    }
    else
	{// 距離が最小値と最大値の範囲内にあるかをチェックするモード
        if (dist < m_min_length) { target = m_min_length; active = true; }
        else if (dist > m_max_length) { target = m_max_length; active = true; }
        else active = false;
    }

    if (!active)
	{// 制約がアクティブでない場合は処理しない
        return;
    }

	// 位置誤差を計算
    float c = dist - target;

    const float slop = 0.001f;
    if (std::fabs(c) <= slop) return;
    c = (c > 0.0f) ? (c - slop) : (c + slop);

    const float inlinear_vel_a = m_rb_a->GetInvMass();
    const float inlinear_vel_b = m_rb_b->GetInvMass();
    const float invSum = inlinear_vel_a + inlinear_vel_b;
    if (invSum <= 0.0f)
	{// 両方の物体が無限質量の場合は位置修正できないため、処理しない
        return;
    }

    const float beta_pos = 1.0f;

    VECTOR3 corr = n * (beta_pos * c / invSum);

    VECTOR3 new_vel_a = pos_a + corr * inlinear_vel_a;
    VECTOR3 new_vel_b = pos_b - corr * inlinear_vel_b;

	// 位置制約を適用
    if (m_rb_a->HasConstraints(RIGID_BODY_CONSTRAINTS::FREEZE_POS_X)) new_vel_a.x = pos_a.x;
    if (m_rb_a->HasConstraints(RIGID_BODY_CONSTRAINTS::FREEZE_POS_Y)) new_vel_a.y = pos_a.y;
    if (m_rb_a->HasConstraints(RIGID_BODY_CONSTRAINTS::FREEZE_POS_Z)) new_vel_a.z = pos_a.z;

    if (m_rb_b->HasConstraints(RIGID_BODY_CONSTRAINTS::FREEZE_POS_X)) new_vel_b.x = pos_b.x;
    if (m_rb_b->HasConstraints(RIGID_BODY_CONSTRAINTS::FREEZE_POS_Y)) new_vel_b.y = pos_b.y;
    if (m_rb_b->HasConstraints(RIGID_BODY_CONSTRAINTS::FREEZE_POS_Z)) new_vel_b.z = pos_b.z;

    ta->SetPos(new_vel_a);
    tb->SetPos(new_vel_b);
}